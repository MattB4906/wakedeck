// ProfileEditorDialog: add or edit one computer. What people change every day is
// on top, in three groups with a Test button each that uses the real engine; the
// rest is under "More options". OK only when the same validation the file format
// uses is satisfied.
#pragma once

#include <QDialog>
#include <QString>
#include <functional>
#include <optional>

#include "engine/ComputerSetup.h"
#include "engine/Moonlight.h"
#include "engine/Profile.h"
#include "engine/ProgramApprovals.h"
#include "engine/QtWaker.h"
#include "engine/Tailscale.h"

class QCheckBox;
class QComboBox;
class QFormLayout;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QSpinBox;
class QToolButton;
class QVBoxLayout;

namespace wakedeck::app {

class CommandFields;
class QualitiesEditor;

class ProfileEditorDialog final : public QDialog {
    Q_OBJECT
public:
    ProfileEditorDialog(const Profile& initial, bool isNew, QWidget* parent = nullptr);

    void setProfile(const Profile& profile);              // fills the fields
    std::optional<Profile> collect(QString* error) const;  // reads and validates the fields
    Profile result() const { return result_; }             // valid after accept()

    void setTailscaleReaderFactory(TailscaleReaderFactory factory) {
        tailscaleReaderFactory_ = std::move(factory);
    }
    void applyTailscalePeer(const TailscalePeer& peer);

    // "Find…" beside "Device at home" offers what this finds in Tailscale's answer.
    void setHomeDeviceFinder(HomeDeviceFinder finder) { homeDeviceFinder_ = std::move(finder); }
    void applyHomeDevice(const HomeDeviceOption& device);  // the name, and the address to send to

    // Makes what "Test wake" sends the request with (default: makeWaker).
    void setWakerFactory(WakerFactory factory) { wakerFactory_ = std::move(factory); }

    void setMoreOptionsShown(bool shown);
    bool moreOptionsShown() const;

    // "Choose from Moonlight…" next to "App to stream": reads what Moonlight has
    // saved through this reader (default: readMoonlightFile(); the window hands
    // in its own, so tests use a fake) and fills the field with the app chosen.
    using MoonlightReaderFn = std::function<MoonlightReadResult()>;
    void setMoonlightReader(MoonlightReaderFn reader) { moonlightReader_ = std::move(reader); }
    void applyMoonlightApp(const QString& app);  // fills "App to stream"

    // "Test" runs a wake command typed here, but one that came with the computer
    // only when it is approved in this file. Without this call: never.
    void setApprovals(ProgramApprovals approvals) { approvals_ = std::move(approvals); }

private:
    // What stopped collect(): the words, and the field to correct.
    struct Problem {
        QString text;
        QWidget* field = nullptr;
    };

    void buildUi();
    void buildComputer(QVBoxLayout* layout);
    void buildWake(QVBoxLayout* layout);
    void buildClient(QVBoxLayout* layout);
    void buildMoreOptions(QVBoxLayout* layout);
    void buildBackup();
    void showWake(const std::optional<WakeConfig>& wake);
    void showBackup(const std::optional<WakeRoute>& backup);
    void updateEnabledFields();
    void updateWakeFields();
    void updateBackupFields();
    void updateClientFields();
    bool wakesByCommand() const;
    bool hasHiddenChoices() const;  // something under "More options" is set, so it is shown

    std::optional<Profile> collectProfile(Problem& problem) const;
    std::optional<WakeConfig> collectWake(Problem& problem) const;
    bool collectPacket(WakeConfig& wake, Problem& problem) const;
    bool collectCommand(WakeConfig& wake, Problem& problem) const;
    std::optional<WakeRoute> collectBackup(Problem& problem) const;
    bool collectBackupPacket(WakeRoute& route, Problem& problem) const;
    bool collectClient(ClientConfig& client, Problem& problem) const;

    void onAccept();
    bool mayTestWake(const Profile& profile) const;
    void findHomeDevice();
    void pickHomeDevice(const TailscaleStatus& status);
    void testWake();
    void testCheck();
    void chooseTailscale();
    void chooseMoonlightApp();
    void findClient();
    void browseClient();

    TailscaleReaderFactory tailscaleReaderFactory_ = makeTailscaleReader;
    std::optional<ProgramApprovals> approvals_;
    MoonlightReaderFn moonlightReader_ = [] { return readMoonlightFile(); };
    HomeDeviceFinder homeDeviceFinder_;
    WakerFactory wakerFactory_ = makeWaker;

    QScrollArea* scroll_ = nullptr;
    QFormLayout* wakeForm_ = nullptr;
    QFormLayout* clientForm_ = nullptr;
    QFormLayout* moreForm_ = nullptr;
    QFormLayout* backupForm_ = nullptr;
    QToolButton* moreButton_ = nullptr;
    QWidget* more_ = nullptr;

    QLineEdit* nameEdit_ = nullptr;
    QLineEdit* notesEdit_ = nullptr;

    QCheckBox* wakeEnabled_ = nullptr;
    QComboBox* wakeMethodCombo_ = nullptr;       // a wake request over the network, or a program
    CommandFields* wakeCommand_ = nullptr;
    QLineEdit* homeDeviceEdit_ = nullptr;
    QPushButton* findHomeDeviceButton_ = nullptr;
    QWidget* homeDeviceRow_ = nullptr;
    QLineEdit* macEdit_ = nullptr;
    QComboBox* destinationModeCombo_ = nullptr;  // every local network, or a specific address
    QLineEdit* destinationEdit_ = nullptr;
    int packetResend_ = WakeConfig::kDefaultResendSeconds;
    int commandResend_ = 0;
    bool testingWake_ = false;
    QSpinBox* resendSpin_ = nullptr;             // seconds; 0 is shown as "Only once"
    QLineEdit* portsEdit_ = nullptr;
    QSpinBox* repeatSpin_ = nullptr;
    QSpinBox* intervalSpin_ = nullptr;
    QPushButton* wakeTestButton_ = nullptr;
    QLabel* wakeTestLabel_ = nullptr;

    QGroupBox* backupBox_ = nullptr;             // checked: there is a second way
    QComboBox* backupMethodCombo_ = nullptr;
    QComboBox* backupModeCombo_ = nullptr;
    QLineEdit* backupDestinationEdit_ = nullptr;
    QLineEdit* backupMacEdit_ = nullptr;
    CommandFields* backupCommand_ = nullptr;

    QComboBox* kindCombo_ = nullptr;
    QLineEdit* hostEdit_ = nullptr;
    QPushButton* chooseTailscaleButton_ = nullptr;
    QSpinBox* portSpin_ = nullptr;
    QSpinBox* probeTimeoutSpin_ = nullptr;
    QSpinBox* pollSpin_ = nullptr;
    QSpinBox* overallSpin_ = nullptr;
    QPushButton* checkTestButton_ = nullptr;
    QLabel* checkTestLabel_ = nullptr;
    bool showingTailscalePickerFeedback_ = false;

    QComboBox* clientCombo_ = nullptr;
    QLineEdit* clientPathEdit_ = nullptr;
    QPushButton* browseButton_ = nullptr;
    QWidget* clientPathRow_ = nullptr;
    QWidget* appRow_ = nullptr;
    QualitiesEditor* qualities_ = nullptr;
    QLineEdit* sshUserEdit_ = nullptr;
    QComboBox* launchCombo_ = nullptr;
    QLineEdit* appEdit_ = nullptr;
    QPushButton* chooseMoonlightAppButton_ = nullptr;
    QLineEdit* argsEdit_ = nullptr;
    QPushButton* clientTestButton_ = nullptr;
    QLabel* clientTestLabel_ = nullptr;
    bool showingMoonlightPickerFeedback_ = false;

    // The profile as it was handed in. Settings this dialog does not show are
    // taken over from it, so that editing never loses them.
    Profile base_;
    QString argumentsShown_;  // what argsEdit_ showed for base_
    Profile result_;
};

}  // namespace wakedeck::app
