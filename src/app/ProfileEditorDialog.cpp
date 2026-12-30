#include "ProfileEditorDialog.h"

#include <QAbstractSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QEvent>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <chrono>

#include "CommandFields.h"
#include "QualitiesEditor.h"
#include "core/MacAddress.h"
#include "core/WakePlan.h"
#include "engine/ArgumentText.h"
#include "engine/ClientLauncher.h"
#include "engine/ProgramGuard.h"
#include "engine/QtWaker.h"
#include "engine/ServiceProbe.h"

namespace wakedeck::app {
namespace {

QString portsText(const std::vector<std::uint16_t>& ports) {
    QStringList parts;
    for (std::uint16_t port : ports) parts << QString::number(port);
    return parts.join(QStringLiteral(","));
}

// Seconds in the field, milliseconds in the profile: a value nobody changed
// keeps its exact milliseconds.
int shownSeconds(int ms) {
    return std::max(1, ms / 1000);
}

int editedMs(int seconds, int originalMs) {
    return seconds == shownSeconds(originalMs) ? originalMs : seconds * 1000;
}

// Scrolls up and down only: it is always wide enough for the fields it holds,
// which change with what is chosen.
class FieldsArea final : public QScrollArea {
public:
    using QScrollArea::QScrollArea;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {  // QScrollArea watches its widget already
        if (watched == widget() && event->type() == QEvent::LayoutRequest) {
            setMinimumWidth(widget()->minimumSizeHint().width() + verticalScrollBar()->sizeHint().width());
        }
        return QScrollArea::eventFilter(watched, event);
    }
};

// Scrolling through the dialog must not change the value under the pointer.
class WheelGuard final : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        const auto* widget = qobject_cast<QWidget*>(watched);
        if (event->type() != QEvent::Wheel || !widget || widget->hasFocus()) return QObject::eventFilter(watched, event);
        event->ignore();  // goes on to the scroll area
        return true;
    }
};

QFormLayout* newForm(QWidget* box) {
    auto* form = new QFormLayout(box);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    return form;
}

QLineEdit* newEdit(QWidget* parent, const char* name, const QString& placeholder) {
    auto* edit = new QLineEdit(parent);
    edit->setObjectName(QLatin1String(name));
    edit->setPlaceholderText(placeholder);
    return edit;
}

QComboBox* newCombo(QWidget* parent, const char* name) {
    auto* combo = new QComboBox(parent);
    combo->setObjectName(QLatin1String(name));
    // The longest entry must not decide how narrow the dialog can be.
    combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    combo->setMinimumContentsLength(24);
    return combo;
}

QSpinBox* newSpin(QWidget* parent, const char* name, int from, int to, const QString& suffix) {
    auto* spin = new QSpinBox(parent);
    spin->setObjectName(QLatin1String(name));
    spin->setRange(from, to);
    spin->setSuffix(suffix);
    return spin;
}

QLabel* newResultLabel(QWidget* parent, const char* name) {
    auto* label = new QLabel(parent);
    label->setObjectName(QLatin1String(name));
    label->setWordWrap(true);
    return label;
}

// A field and what goes with it, as one widget so that the whole row can go away.
QWidget* newRow(QWidget* parent, QWidget* left, QWidget* right) {
    auto* row = new QWidget(parent);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(left, qobject_cast<QLineEdit*>(left) ? 1 : 0);
    layout->addWidget(right, qobject_cast<QLabel*>(right) ? 1 : 0);
    return row;
}

void addDestinationModes(QComboBox* combo) {
    combo->addItem(QStringLiteral("Every local network this Mac is on"), destinationModeName(WakeDestination::LocalNetworks));
    combo->addItem(QStringLiteral("A specific address"), destinationModeName(WakeDestination::Address));
}

bool isAddressMode(const QComboBox* combo) {
    return combo->currentData().toString() == destinationModeName(WakeDestination::Address);
}

}  // namespace

ProfileEditorDialog::ProfileEditorDialog(const Profile& initial, bool isNew, QWidget* parent) : QDialog(parent) {
    setWindowTitle(isNew ? QStringLiteral("Add a computer") : QStringLiteral("Edit %1").arg(initial.name));
    setModal(true);
    buildUi();
    setProfile(initial);
    setMoreOptionsShown(hasHiddenChoices());
    // As tall as is comfortable, but never taller than the screen: the rest scrolls.
    const QScreen* on = parent ? parent->screen() : screen();
    resize(660, std::min(700, on->availableGeometry().height() - 100));
}

// ---- Building the fields -------------------------------------------------------

void ProfileEditorDialog::buildUi() {
    auto* outer = new QVBoxLayout(this);
    scroll_ = new FieldsArea(this);
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    auto* content = new QWidget(scroll_);
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 8, 0);
    buildComputer(layout);
    buildWake(layout);
    buildClient(layout);
    buildMoreOptions(layout);
    layout->addStretch();
    scroll_->setWidget(content);
    outer->addWidget(scroll_, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->setObjectName(QStringLiteral("buttons"));
    connect(buttons, &QDialogButtonBox::accepted, this, &ProfileEditorDialog::onAccept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    outer->addWidget(buttons);

    auto* wheel = new WheelGuard(this);
    for (QWidget* field : content->findChildren<QWidget*>()) {
        if (!qobject_cast<QComboBox*>(field) && !qobject_cast<QAbstractSpinBox*>(field)) continue;
        field->setFocusPolicy(Qt::StrongFocus);
        field->installEventFilter(wheel);
    }
    // Return means OK here, never one of the buttons beside a field.
    for (QPushButton* button : content->findChildren<QPushButton*>()) button->setAutoDefault(false);
}

void ProfileEditorDialog::buildComputer(QVBoxLayout* layout) {
    auto* box = new QGroupBox(QStringLiteral("Computer"), this);
    auto* form = newForm(box);
    nameEdit_ = newEdit(box, "nameEdit", QStringLiteral("for example Living Room PC"));
    form->addRow(QStringLiteral("Name:"), nameEdit_);
    hostEdit_ = newEdit(box, "hostEdit", QStringLiteral("the computer's Tailscale name or address"));
    chooseTailscaleButton_ = new QPushButton(QStringLiteral("Choose from Tailscale…"), box);
    chooseTailscaleButton_->setObjectName(QStringLiteral("chooseTailscaleButton"));
    form->addRow(QStringLiteral("Address:"), newRow(box, hostEdit_, chooseTailscaleButton_));
    checkTestButton_ = new QPushButton(QStringLiteral("Test check"), box);
    checkTestLabel_ = newResultLabel(box, "checkTestLabel");
    form->addRow(newRow(box, checkTestButton_, checkTestLabel_));
    layout->addWidget(box);
    connect(chooseTailscaleButton_, &QPushButton::clicked, this, &ProfileEditorDialog::chooseTailscale);
    connect(checkTestButton_, &QPushButton::clicked, this, &ProfileEditorDialog::testCheck);
}

void ProfileEditorDialog::buildWake(QVBoxLayout* layout) {
    auto* box = new QGroupBox(QStringLiteral("Wake"), this);
    wakeForm_ = newForm(box);
    wakeEnabled_ = new QCheckBox(QStringLiteral("Wake this computer when it does not answer"), box);
    wakeEnabled_->setObjectName(QStringLiteral("wakeEnabled"));
    wakeForm_->addRow(wakeEnabled_);

    wakeMethodCombo_ = newCombo(box, "wakeMethodCombo");
    wakeMethodCombo_->addItem(QStringLiteral("Send a wake request over the network"), wakeMethodName(WakeMethod::MagicPacket));
    wakeMethodCombo_->addItem(QStringLiteral("Run my own command"), wakeMethodName(WakeMethod::Command));
    wakeForm_->addRow(QStringLiteral("How:"), wakeMethodCombo_);

    macEdit_ = newEdit(box, "macEdit", QStringLiteral("00:00:5E:00:53:2A"));
    macEdit_->setToolTip(QStringLiteral("Also called MAC or physical address. On the PC, open Settings, then Network & internet, "
                                        "then Ethernet, and look for \"Physical address (MAC)\"."));
    wakeForm_->addRow(QStringLiteral("Network card (MAC):"), macEdit_);
    destinationModeCombo_ = newCombo(box, "destinationModeCombo");
    addDestinationModes(destinationModeCombo_);
    wakeForm_->addRow(QStringLiteral("Send to:"), destinationModeCombo_);
    destinationEdit_ = newEdit(box, "destinationEdit", QStringLiteral("usually ends in .255, for example 192.168.1.255"));
    wakeForm_->addRow(QStringLiteral("Address to send to:"), destinationEdit_);

    wakeCommand_ = new CommandFields(QStringLiteral("wake"), true, box);
    wakeForm_->addRow(wakeCommand_);

    homeDeviceEdit_ = newEdit(box, "homeDeviceEdit", QStringLiteral("optional, for example apple-tv"));
    homeDeviceEdit_->setToolTip(QStringLiteral("A device that is always on at home and passes the wake request on, when you play "
                                               "from somewhere else. WakeDeck tells you when Tailscale shows it offline."));
    findHomeDeviceButton_ = new QPushButton(QStringLiteral("Find…"), box);
    findHomeDeviceButton_->setObjectName(QStringLiteral("findHomeDeviceButton"));
    homeDeviceRow_ = newRow(box, homeDeviceEdit_, findHomeDeviceButton_);
    wakeForm_->addRow(QStringLiteral("Device at home:"), homeDeviceRow_);

    wakeTestButton_ = new QPushButton(QStringLiteral("Test wake"), box);
    wakeTestButton_->setObjectName(QStringLiteral("wakeTestButton"));
    wakeTestLabel_ = newResultLabel(box, "wakeTestLabel");
    wakeForm_->addRow(newRow(box, wakeTestButton_, wakeTestLabel_));
    layout->addWidget(box);

    connect(wakeEnabled_, &QCheckBox::toggled, this, [this](bool) { updateEnabledFields(); });
    connect(destinationModeCombo_, &QComboBox::currentIndexChanged, this, [this](int) { updateEnabledFields(); });
    connect(wakeMethodCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        // A command may have side effects. Never inherit a packet's repeat interval.
        if (wakesByCommand()) {
            packetResend_ = resendSpin_->value();
            resendSpin_->setValue(commandResend_);
        } else {
            commandResend_ = resendSpin_->value();
            resendSpin_->setValue(packetResend_);
        }
        updateEnabledFields();
    });
    connect(findHomeDeviceButton_, &QPushButton::clicked, this, &ProfileEditorDialog::findHomeDevice);
    connect(wakeTestButton_, &QPushButton::clicked, this, &ProfileEditorDialog::testWake);
}

void ProfileEditorDialog::buildClient(QVBoxLayout* layout) {
    auto* box = new QGroupBox(QStringLiteral("Connect"), this);
    clientForm_ = newForm(box);
    clientCombo_ = newCombo(box, "clientCombo");
    clientCombo_->addItem(QStringLiteral("Nothing, just tell me when it is ready"), QStringLiteral("none"));
    clientCombo_->addItem(QStringLiteral("Moonlight"), QStringLiteral("moonlight"));
    clientCombo_->addItem(QStringLiteral("Another application"), QStringLiteral("custom"));
    clientForm_->addRow(QStringLiteral("Open:"), clientCombo_);

    launchCombo_ = newCombo(box, "launchCombo");
    launchCombo_->addItem(QStringLiteral("Open Moonlight"), QStringLiteral("open"));
    launchCombo_->addItem(QStringLiteral("Start streaming an app"), QStringLiteral("stream"));
    clientForm_->addRow(QStringLiteral("When ready:"), launchCombo_);
    appEdit_ = newEdit(box, "appEdit", QStringLiteral("Desktop"));
    chooseMoonlightAppButton_ = new QPushButton(QStringLiteral("Choose from Moonlight…"), box);
    chooseMoonlightAppButton_->setObjectName(QStringLiteral("chooseMoonlightAppButton"));
    appRow_ = newRow(box, appEdit_, chooseMoonlightAppButton_);
    clientForm_->addRow(QStringLiteral("App to stream:"), appRow_);
    qualities_ = new QualitiesEditor(box);
    clientForm_->addRow(QStringLiteral("Picture quality:"), qualities_);

    clientPathEdit_ = newEdit(box, "clientPathEdit", QString());
    browseButton_ = new QPushButton(QStringLiteral("Browse…"), box);
    clientPathRow_ = newRow(box, clientPathEdit_, browseButton_);
    clientForm_->addRow(QStringLiteral("Application:"), clientPathRow_);
    argsEdit_ = newEdit(box, "argsEdit", QStringLiteral("arguments separated by spaces; {host} becomes the host"));
    argsEdit_->setToolTip(QStringLiteral("Put quotes around an argument that contains spaces, for example \"My Desktop\"."));
    clientForm_->addRow(QStringLiteral("Arguments:"), argsEdit_);

    clientTestButton_ = new QPushButton(QStringLiteral("Find client"), box);
    clientTestLabel_ = newResultLabel(box, "clientTestLabel");
    clientForm_->addRow(newRow(box, clientTestButton_, clientTestLabel_));
    layout->addWidget(box);
    connect(clientCombo_, &QComboBox::currentIndexChanged, this, [this](int) { updateEnabledFields(); });
    connect(launchCombo_, &QComboBox::currentIndexChanged, this, [this](int) { updateEnabledFields(); });
    connect(browseButton_, &QPushButton::clicked, this, &ProfileEditorDialog::browseClient);
    connect(clientTestButton_, &QPushButton::clicked, this, &ProfileEditorDialog::findClient);
    connect(chooseMoonlightAppButton_, &QPushButton::clicked, this, &ProfileEditorDialog::chooseMoonlightApp);
}

void ProfileEditorDialog::buildMoreOptions(QVBoxLayout* layout) {
    moreButton_ = new QToolButton(this);
    moreButton_->setObjectName(QStringLiteral("moreOptionsButton"));
    moreButton_->setText(QStringLiteral("More options"));
    moreButton_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    moreButton_->setAutoRaise(true);
    moreButton_->setCheckable(true);
    layout->addWidget(moreButton_);
    more_ = new QWidget(this);
    auto* moreLayout = new QVBoxLayout(more_);
    moreLayout->setContentsMargins(0, 0, 0, 0);
    buildBackup();
    moreLayout->addWidget(backupBox_);

    auto* details = new QGroupBox(QStringLiteral("Details"), more_);
    moreForm_ = newForm(details);
    kindCombo_ = newCombo(details, "kindCombo");
    kindCombo_->addItem(QStringLiteral("Sunshine (Moonlight host)"), QStringLiteral("sunshine"));
    kindCombo_->addItem(QStringLiteral("TCP port (Remote Desktop, SSH, anything)"), QStringLiteral("tcp"));
    moreForm_->addRow(QStringLiteral("Service:"), kindCombo_);
    portSpin_ = newSpin(details, "portSpin", 1, 65535, QString());
    moreForm_->addRow(QStringLiteral("Port:"), portSpin_);
    probeTimeoutSpin_ = newSpin(details, "probeTimeoutSpin", 100, 60000, QStringLiteral(" ms"));
    moreForm_->addRow(QStringLiteral("Each check waits:"), probeTimeoutSpin_);
    pollSpin_ = newSpin(details, "pollSpin", 1, 600, QStringLiteral(" s"));
    moreForm_->addRow(QStringLiteral("Check every:"), pollSpin_);
    overallSpin_ = newSpin(details, "overallSpin", 1, 3600, QStringLiteral(" s"));
    moreForm_->addRow(QStringLiteral("Give up after:"), overallSpin_);

    resendSpin_ = newSpin(details, "resendSpin", 0, WakeConfig::kMaxResendSeconds, QStringLiteral(" s"));
    resendSpin_->setSpecialValueText(QStringLiteral("Only once"));
    resendSpin_->setToolTip(QStringLiteral("While waiting for the service, send the whole wake request again this often. "
                                           "Only once, or 5 to 600 seconds."));
    moreForm_->addRow(QStringLiteral("Send again every:"), resendSpin_);
    portsEdit_ = newEdit(details, "portsEdit", QStringLiteral("9,7"));
    moreForm_->addRow(QStringLiteral("Wake request ports:"), portsEdit_);
    repeatSpin_ = newSpin(details, "repeatSpin", 1, 100, QString());
    moreForm_->addRow(QStringLiteral("Packets per port:"), repeatSpin_);
    intervalSpin_ = newSpin(details, "intervalSpin", 0, 10000, QStringLiteral(" ms"));
    moreForm_->addRow(QStringLiteral("Pause between packets:"), intervalSpin_);

    sshUserEdit_ = newEdit(details, "sshUserEdit", QStringLiteral("optional, your user name on the PC"));
    sshUserEdit_->setToolTip(QStringLiteral("When the PC is awake but Sunshine does not answer, WakeDeck can open a Terminal "
                                            "connection to the PC with this name. The PC must allow SSH."));
    moreForm_->addRow(QStringLiteral("SSH user:"), sshUserEdit_);
    notesEdit_ = newEdit(details, "notesEdit", QString());
    moreForm_->addRow(QStringLiteral("Notes:"), notesEdit_);
    moreLayout->addWidget(details);
    layout->addWidget(more_);

    connect(moreButton_, &QToolButton::toggled, this, &ProfileEditorDialog::setMoreOptionsShown);
    connect(kindCombo_, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (index == 0 && portSpin_->value() == 3389) portSpin_->setValue(47989);
        if (index == 1 && portSpin_->value() == 47989) portSpin_->setValue(3389);
    });
}

void ProfileEditorDialog::buildBackup() {
    backupBox_ = new QGroupBox(QStringLiteral("Also try a second way to wake it"), more_);
    backupBox_->setObjectName(QStringLiteral("backupBox"));
    backupBox_->setCheckable(true);
    backupForm_ = newForm(backupBox_);
    auto* hint = new QLabel(QStringLiteral("Used together with the first way, so that one of them still works when the other fails."),
                            backupBox_);
    hint->setWordWrap(true);
    backupForm_->addRow(hint);
    backupMethodCombo_ = newCombo(backupBox_, "backupMethodCombo");
    backupMethodCombo_->addItem(QStringLiteral("Send a wake request over the network"), wakeMethodName(WakeMethod::MagicPacket));
    backupMethodCombo_->addItem(QStringLiteral("Run my own command"), wakeMethodName(WakeMethod::Command));
    backupForm_->addRow(QStringLiteral("How:"), backupMethodCombo_);
    backupModeCombo_ = newCombo(backupBox_, "backupModeCombo");
    addDestinationModes(backupModeCombo_);
    backupForm_->addRow(QStringLiteral("Send to:"), backupModeCombo_);
    backupDestinationEdit_ = newEdit(backupBox_, "backupDestinationEdit", QStringLiteral("for example 192.168.1.255"));
    backupForm_->addRow(QStringLiteral("Address to send to:"), backupDestinationEdit_);
    backupMacEdit_ = newEdit(backupBox_, "backupMacEdit", QStringLiteral("leave empty to use the one above"));
    backupForm_->addRow(QStringLiteral("Network card (MAC):"), backupMacEdit_);
    backupCommand_ = new CommandFields(QStringLiteral("backup"), true, backupBox_);
    backupForm_->addRow(backupCommand_);
    connect(backupBox_, &QGroupBox::toggled, this, [this](bool) { updateBackupFields(); });
    connect(backupMethodCombo_, &QComboBox::currentIndexChanged, this, [this](int) { updateBackupFields(); });
    connect(backupModeCombo_, &QComboBox::currentIndexChanged, this, [this](int) { updateBackupFields(); });
}

// ---- Filling the fields --------------------------------------------------------

void ProfileEditorDialog::setProfile(const Profile& profile) {
    base_ = profile;
    nameEdit_->setText(profile.name);
    notesEdit_->setText(profile.notes);
    showWake(profile.wake);
    showBackup(profile.wake ? profile.wake->backup : std::nullopt);

    kindCombo_->setCurrentIndex(profile.check.kind == ProbeKind::Sunshine ? 0 : 1);
    hostEdit_->setText(profile.check.host);
    portSpin_->setValue(profile.check.port);
    probeTimeoutSpin_->setValue(profile.check.timeoutMs);
    pollSpin_->setValue(shownSeconds(profile.pollIntervalMs));
    overallSpin_->setValue(shownSeconds(profile.overallTimeoutMs));

    const ClientConfig& client = profile.client;
    clientCombo_->setCurrentIndex(clientCombo_->findData(presetName(client.preset)));
    clientPathEdit_->setText(client.path);
    launchCombo_->setCurrentIndex(client.launchMode == QLatin1String("stream") ? 1 : 0);
    appEdit_->setText(client.appName);
    argsEdit_->setText(joinArguments(client.arguments));
    argumentsShown_ = argsEdit_->text();
    qualities_->setQualities(client.qualities, client.quality);
    sshUserEdit_->setText(client.sshUser);
    updateEnabledFields();
}

void ProfileEditorDialog::showWake(const std::optional<WakeConfig>& wake) {
    const bool command = wake && wake->method == WakeMethod::Command;
    const bool packet = wake && !command;
    wakeEnabled_->setChecked(wake.has_value());
    wakeMethodCombo_->setCurrentIndex(command ? 1 : 0);
    macEdit_->setText(packet || (wake && wake->hasMac()) ? QString::fromStdString(wake->mac.toString()) : QString());
    const WakeTarget target = packet ? wake->target : WakeTarget{};
    const WakeDestination mode = packet ? wake->destinationMode : WakeDestination::Address;  // as before 1.2
    destinationModeCombo_->setCurrentIndex(destinationModeCombo_->findData(destinationModeName(mode)));
    destinationEdit_->setText(QString::fromStdString(target.destination));
    portsEdit_->setText(portsText(target.ports));
    repeatSpin_->setValue(static_cast<int>(target.repeat));
    intervalSpin_->setValue(static_cast<int>(target.interval.count()));
    packetResend_ = packet ? wake->resendSeconds : WakeConfig::kDefaultResendSeconds;
    commandResend_ = command ? wake->resendSeconds : 0;
    resendSpin_->setValue(command ? commandResend_ : packetResend_);
    homeDeviceEdit_->setText(wake ? wake->homeDevice : QString());
    if (command) {
        wakeCommand_->setCommand(wake->program, wake->arguments, wake->timeoutSeconds);
    } else {
        wakeCommand_->setCommand(QString(), {}, WakeRoute::kDefaultTimeoutSeconds);
    }
}

void ProfileEditorDialog::showBackup(const std::optional<WakeRoute>& backup) {
    const WakeRoute route = backup.value_or(WakeRoute{});
    backupBox_->setChecked(backup.has_value());
    backupMethodCombo_->setCurrentIndex(route.method == WakeMethod::Command ? 1 : 0);
    backupModeCombo_->setCurrentIndex(backupModeCombo_->findData(destinationModeName(route.destinationMode)));
    backupDestinationEdit_->setText(QString::fromStdString(route.target.destination));
    backupMacEdit_->setText(route.mac ? QString::fromStdString(route.mac->toString()) : QString());
    backupCommand_->setCommand(route.program, route.arguments, route.timeoutSeconds);
}

bool ProfileEditorDialog::wakesByCommand() const {
    return wakeMethodCombo_->currentData().toString() == wakeMethodName(WakeMethod::Command);
}

bool ProfileEditorDialog::hasHiddenChoices() const {
    return (base_.wake && base_.wake->backup) || !base_.client.sshUser.isEmpty() || base_.check.kind == ProbeKind::Tcp;
}

void ProfileEditorDialog::setMoreOptionsShown(bool shown) {
    moreButton_->setChecked(shown);
    moreButton_->setArrowType(shown ? Qt::DownArrow : Qt::RightArrow);
    more_->setVisible(shown);
    updateClientFields();
}

bool ProfileEditorDialog::moreOptionsShown() const {
    return moreButton_->isChecked();
}

// Fields that do not apply to what is chosen are switched off, and their rows
// go away, so that only what matters is on screen.
void ProfileEditorDialog::updateEnabledFields() {
    updateWakeFields();
    updateBackupFields();
    updateClientFields();
}

void ProfileEditorDialog::updateWakeFields() {
    const bool wake = wakeEnabled_->isChecked();
    const bool packets = wake && !wakesByCommand();
    const bool address = packets && isAddressMode(destinationModeCombo_);
    for (QWidget* field : {static_cast<QWidget*>(macEdit_), static_cast<QWidget*>(destinationModeCombo_)}) {
        field->setEnabled(packets);
        wakeForm_->setRowVisible(field, packets);
    }
    for (QWidget* field : {static_cast<QWidget*>(portsEdit_), static_cast<QWidget*>(repeatSpin_), static_cast<QWidget*>(intervalSpin_)}) {
        field->setEnabled(packets);
        moreForm_->setRowVisible(field, packets);
    }
    destinationEdit_->setEnabled(address);
    wakeForm_->setRowVisible(destinationEdit_, address);
    wakeCommand_->setEnabled(wake && wakesByCommand());
    wakeForm_->setRowVisible(wakeCommand_, wake && wakesByCommand());
    wakeMethodCombo_->setEnabled(wake);
    wakeForm_->setRowVisible(wakeMethodCombo_, wake);
    wakeForm_->setRowVisible(homeDeviceRow_, wake);
    wakeForm_->setRowVisible(wakeTestButton_->parentWidget(), wake);
    wakeTestButton_->setEnabled(wake && !testingWake_);
    resendSpin_->setEnabled(wake);
    moreForm_->setRowVisible(resendSpin_, wake);
    backupBox_->setVisible(wake);
}

void ProfileEditorDialog::updateBackupFields() {
    const bool on = backupBox_->isChecked();
    const bool packet = backupMethodCombo_->currentIndex() == 0;
    backupForm_->setRowVisible(backupMethodCombo_, on);
    backupForm_->setRowVisible(backupModeCombo_, on && packet);
    backupForm_->setRowVisible(backupDestinationEdit_, on && packet && isAddressMode(backupModeCombo_));
    backupForm_->setRowVisible(backupMacEdit_, on && packet);
    backupForm_->setRowVisible(backupCommand_, on && !packet);
}

void ProfileEditorDialog::updateClientFields() {
    const QString preset = clientCombo_->currentData().toString();
    const bool moonlight = preset == QLatin1String("moonlight");
    const bool custom = preset == QLatin1String("custom");
    const bool stream = moonlight && launchCombo_->currentData().toString() == QLatin1String("stream");
    clientPathEdit_->setEnabled(moonlight || custom);
    browseButton_->setEnabled(moonlight || custom);
    clientPathEdit_->setPlaceholderText(moonlight ? QStringLiteral("leave empty to find Moonlight automatically")
                                                  : QStringLiteral("full path to the application or executable"));
    launchCombo_->setEnabled(moonlight);
    appEdit_->setEnabled(stream);
    chooseMoonlightAppButton_->setEnabled(stream);
    if (!stream && showingMoonlightPickerFeedback_) {
        clientTestLabel_->clear();
        showingMoonlightPickerFeedback_ = false;
    }
    argsEdit_->setEnabled(custom);
    clientTestButton_->setEnabled(moonlight || custom);

    // Where Moonlight is matters only to those who keep it somewhere unusual.
    const bool path = custom || (moonlight && (moreOptionsShown() || !clientPathEdit_->text().isEmpty()));
    clientForm_->setRowVisible(launchCombo_, moonlight);
    clientForm_->setRowVisible(appRow_, stream);
    clientForm_->setRowVisible(qualities_, stream);
    clientForm_->setRowVisible(clientPathRow_, path);
    clientForm_->setRowVisible(argsEdit_, custom);
    clientForm_->setRowVisible(clientTestButton_->parentWidget(), moonlight || custom);
}

// ---- Reading the fields --------------------------------------------------------

bool ProfileEditorDialog::collectPacket(WakeConfig& wake, Problem& problem) const {
    const auto mac = MacAddress::parse(macEdit_->text().toStdString());
    if (!mac) {
        problem = {QStringLiteral("The network card address (MAC) is not valid. Example: 00:00:5E:00:53:2A."), macEdit_};
        return false;
    }
    wake.mac = *mac;
    const bool address = isAddressMode(destinationModeCombo_);
    wake.destinationMode = address ? WakeDestination::Address : WakeDestination::LocalNetworks;
    // Every local network: the address is not used and is stored empty.
    wake.target.destination = address ? destinationEdit_->text().trimmed().toStdString() : std::string();
    if (address && wake.target.destination.empty()) {
        problem = {QStringLiteral("Enter where to send the wake request, usually the broadcast address of the computer's network, such as 192.168.1.255."),
                   destinationEdit_};
        return false;
    }
    const auto ports = parsePortList(portsEdit_->text().toStdString());
    if (!ports) {
        problem = {QStringLiteral("The wake request ports must be numbers from 1 to 65535 separated by commas, for example 9,7."), portsEdit_};
        return false;
    }
    wake.target.ports = *ports;
    wake.target.repeat = static_cast<unsigned>(repeatSpin_->value());
    wake.target.interval = std::chrono::milliseconds(intervalSpin_->value());
    return true;
}

bool ProfileEditorDialog::collectCommand(WakeConfig& wake, Problem& problem) const {
    const QString wrong = wakeCommand_->problem();
    if (!wrong.isEmpty()) {
        problem = {QStringLiteral("Wake command: %1").arg(wrong), wakeCommand_->firstField()};
        return false;
    }
    wake = WakeConfig::command(wakeCommand_->program(), wakeCommand_->arguments(nullptr).value_or(QStringList()),
                               wakeCommand_->timeoutSeconds());
    // A command needs no MAC address, but a wake request as the second way can use it.
    if (const auto mac = MacAddress::parse(macEdit_->text().toStdString())) wake.mac = *mac;
    return true;
}

std::optional<WakeConfig> ProfileEditorDialog::collectWake(Problem& problem) const {
    WakeConfig wake(MacAddress(MacAddress::Bytes{}), WakeTarget{});
    if (!(wakesByCommand() ? collectCommand(wake, problem) : collectPacket(wake, problem))) return std::nullopt;
    wake.resendSeconds = resendSpin_->value();
    if (!resendSecondsError(wake.resendSeconds).isEmpty()) {
        problem = {QStringLiteral("Send again every: choose Only once (0) or 5 to 600 seconds."), resendSpin_};
        return std::nullopt;
    }
    wake.homeDevice = homeDeviceEdit_->text().trimmed();
    if (backupBox_->isChecked()) {
        wake.backup = collectBackup(problem);
        if (!wake.backup) return std::nullopt;
        if (wake.backup->method == WakeMethod::MagicPacket && !wake.backup->mac && !wake.hasMac()) {
            problem = {QStringLiteral("Second way to wake it: enter the PC's network card address (MAC)."), backupMacEdit_};
            return std::nullopt;
        }
    }
    return wake;
}

std::optional<WakeRoute> ProfileEditorDialog::collectBackup(Problem& problem) const {
    WakeRoute route;
    if (backupMethodCombo_->currentIndex() == 0) {
        // Its ports and pauses are not shown: they stay as they were.
        const bool hadPacket = base_.wake && base_.wake->backup && base_.wake->backup->method == WakeMethod::MagicPacket;
        if (hadPacket) route = *base_.wake->backup;
        if (!collectBackupPacket(route, problem)) return std::nullopt;
        return route;
    }
    const QString wrong = backupCommand_->problem();
    if (!wrong.isEmpty()) {
        problem = {QStringLiteral("Second way to wake it: %1").arg(wrong), backupCommand_->firstField()};
        return std::nullopt;
    }
    // A file may give a command a MAC address too. It is not shown, and not lost.
    if (base_.wake && base_.wake->backup && base_.wake->backup->method == WakeMethod::Command) route.mac = base_.wake->backup->mac;
    route.method = WakeMethod::Command;
    route.program = backupCommand_->program();
    route.arguments = backupCommand_->arguments(nullptr).value_or(QStringList());
    route.timeoutSeconds = backupCommand_->timeoutSeconds();
    return route;
}

bool ProfileEditorDialog::collectBackupPacket(WakeRoute& route, Problem& problem) const {
    const bool address = isAddressMode(backupModeCombo_);
    route.destinationMode = address ? WakeDestination::Address : WakeDestination::LocalNetworks;
    route.target.destination = address ? backupDestinationEdit_->text().trimmed().toStdString() : std::string();
    if (address && route.target.destination.empty()) {
        problem = {QStringLiteral("Second way to wake it: enter where to send the wake request, for example 192.168.1.255."),
                   backupDestinationEdit_};
        return false;
    }
    const QString macText = backupMacEdit_->text().trimmed();
    route.mac = MacAddress::parse(macText.toStdString());
    if (!route.mac && !macText.isEmpty()) {
        problem = {QStringLiteral("Second way to wake it: the network card address (MAC) is not valid. Example: 00:00:5E:00:53:2A."),
                   backupMacEdit_};
        return false;
    }
    return true;
}

bool ProfileEditorDialog::collectClient(ClientConfig& client, Problem& problem) const {
    client.preset = presetFromName(clientCombo_->currentData().toString()).value_or(ClientConfig::Preset::None);
    // Settings that belong to another choice of client go; the rest stays.
    const bool moonlight = client.preset == ClientConfig::Preset::Moonlight;
    const bool custom = client.preset == ClientConfig::Preset::Custom;
    client.path = moonlight || custom ? clientPathEdit_->text().trimmed() : QString();
    client.launchMode = moonlight ? launchCombo_->currentData().toString() : QStringLiteral("open");
    client.appName = client.streams() ? appEdit_->text().trimmed() : QString();
    client.qualities = client.streams() ? qualities_->qualities() : std::vector<StreamQuality>();
    client.quality = client.streams() ? qualities_->selected() : QString();
    if (!custom) {
        client.arguments.clear();
    } else if (argsEdit_->text() != argumentsShown_) {
        QString why;
        const auto arguments = splitArguments(argsEdit_->text(), &why);
        if (!arguments) {
            problem = {QStringLiteral("Arguments: %1.").arg(why), argsEdit_};
            return false;
        }
        client.arguments = *arguments;
    }
    ClientConfig onlyUser;
    onlyUser.sshUser = sshUserEdit_->text().trimmed();
    if (!clientConfigError(onlyUser).isEmpty()) {
        problem = {QStringLiteral("SSH user: use only letters, digits, dots, underscores, hyphens and backslashes, and do not "
                                  "start with a hyphen."),
                   sshUserEdit_};
        return false;
    }
    client.sshUser = onlyUser.sshUser;
    return true;
}

std::optional<Profile> ProfileEditorDialog::collectProfile(Problem& problem) const {
    Profile profile = base_;  // whatever this dialog does not show stays as it was
    profile.name = nameEdit_->text().trimmed();
    if (profile.name.isEmpty()) {
        problem = {QStringLiteral("Give the computer a name."), nameEdit_};
        return std::nullopt;
    }
    profile.notes = notesEdit_->text();

    profile.check.kind = kindCombo_->currentData().toString() == QLatin1String("sunshine") ? ProbeKind::Sunshine : ProbeKind::Tcp;
    profile.check.host = hostEdit_->text().trimmed();
    if (profile.check.host.isEmpty()) {
        problem = {QStringLiteral("Enter the host to check: the computer's Tailscale name or address."), hostEdit_};
        return std::nullopt;
    }
    profile.check.port = static_cast<quint16>(portSpin_->value());
    profile.check.timeoutMs = probeTimeoutSpin_->value();
    profile.pollIntervalMs = editedMs(pollSpin_->value(), base_.pollIntervalMs);
    profile.overallTimeoutMs = editedMs(overallSpin_->value(), base_.overallTimeoutMs);

    profile.wake.reset();
    if (wakeEnabled_->isChecked()) {
        profile.wake = collectWake(problem);
        if (!profile.wake) return std::nullopt;
    }
    if (!collectClient(profile.client, problem)) return std::nullopt;

    // The same validation the profiles file goes through, so what the dialog
    // accepts is exactly what the file accepts.
    return profileFromJson(toJson(profile), &problem.text);
}

std::optional<Profile> ProfileEditorDialog::collect(QString* error) const {
    Problem problem;
    auto profile = collectProfile(problem);
    if (!profile && error) *error = problem.text;
    return profile;
}

void ProfileEditorDialog::onAccept() {
    Problem problem;
    const auto profile = collectProfile(problem);
    if (!profile) {
        // Show the field first, so that it is there when the message goes away.
        if (problem.field) {
            if (more_->isAncestorOf(problem.field)) setMoreOptionsShown(true);
            scroll_->ensureWidgetVisible(problem.field);
        }
        QMessageBox::warning(this, QStringLiteral("Something is missing"), problem.text);
        if (problem.field) problem.field->setFocus();
        return;
    }
    result_ = *profile;
    accept();
}

bool ProfileEditorDialog::mayTestWake(const Profile& profile) const {
    const std::vector<ProgramUse> came = programsFor(base_, ProgramNeed::Wake);
    for (const ProgramUse& use : programsFor(profile, ProgramNeed::Wake)) {
        const bool typedHere = std::none_of(came.begin(), came.end(), [&use](const ProgramUse& old) {
            return old.program == use.program && old.arguments == use.arguments;
        });
        if (!typedHere && !(approvals_ && approvals_->isApproved(use))) return false;
    }
    return true;
}

void ProfileEditorDialog::testWake() {
    if (testingWake_) return;
    QString error;
    const auto profile = collect(&error);
    if (!profile || !profile->wake) {
        wakeTestLabel_->setText(profile ? QStringLiteral("Enable the wake request first.") : error);
        return;
    }
    if (!mayTestWake(*profile)) {
        wakeTestLabel_->setText(QStringLiteral("Not tried: you have not approved this computer's wake command yet. "
                                               "Close this window and use Wake only; WakeDeck then shows it and asks."));
        return;
    }
    const bool command = profile->wake->method == WakeMethod::Command;
    const bool backup = profile->wake->backup.has_value();
    testingWake_ = true;
    wakeTestButton_->setEnabled(false);
    wakeTestLabel_->setText(QStringLiteral("Trying…"));
    Waker* waker = wakerFactory_(*profile->wake, this);
    connect(waker, &Waker::finished, this, [this, waker, command, backup](bool ok, const QString& summary) {
        waker->deleteLater();
        testingWake_ = false;
        updateWakeFields();
        QString text;
        if (!ok) {
            text = QStringLiteral("Failed: %1").arg(summary);
        } else if (backup) {
            text = QStringLiteral("Wake routes: %1. Check the PC to see whether it woke up.").arg(summary);
        } else if (command) {
            text = QStringLiteral("The command finished without an error. Check the PC to see whether it woke up.");
        } else {
            text = QStringLiteral("Sent: %1. Check the PC to see whether it woke up.").arg(summary);
        }
        wakeTestLabel_->setText(text);
    });
    waker->start();
}

void ProfileEditorDialog::applyTailscalePeer(const TailscalePeer& peer) {
    hostEdit_->setText(preferredTailscaleHost(peer));
    if (nameEdit_->text().trimmed().isEmpty()) {
        nameEdit_->setText(peer.displayName());
    }
}

void ProfileEditorDialog::applyHomeDevice(const HomeDeviceOption& device) {
    homeDeviceEdit_->setText(device.name);
    // For a command the address means nothing; the command knows where to go.
    if (wakesByCommand() || device.broadcastAddress.isEmpty()) return;
    destinationModeCombo_->setCurrentIndex(destinationModeCombo_->findData(destinationModeName(WakeDestination::Address)));
    destinationEdit_->setText(device.broadcastAddress);
}

void ProfileEditorDialog::findHomeDevice() {
    TailscaleReader* reader = tailscaleReaderFactory_ ? tailscaleReaderFactory_(this) : nullptr;
    if (!reader) {
        wakeTestLabel_->setText(QStringLiteral("Tailscale is not available on this Mac."));
        return;
    }
    findHomeDeviceButton_->setEnabled(false);
    wakeTestLabel_->setText(QStringLiteral("Looking for devices at home…"));
    connect(reader, &TailscaleReader::finished, this, [this, reader](TailscaleStatus status) {
        reader->deleteLater();
        findHomeDeviceButton_->setEnabled(true);
        wakeTestLabel_->clear();
        pickHomeDevice(status);
    });
    reader->start();
}

void ProfileEditorDialog::pickHomeDevice(const TailscaleStatus& status) {
    if (!status.running()) {
        wakeTestLabel_->setText(QStringLiteral("Tailscale is not connected on this Mac, so WakeDeck cannot look for devices."));
        return;
    }
    const std::vector<HomeDeviceOption> devices = homeDeviceFinder_ ? homeDeviceFinder_(status) : std::vector<HomeDeviceOption>();
    if (devices.empty()) {
        wakeTestLabel_->setText(QStringLiteral("Tailscale shows no device that passes requests on to a home network. An Apple TV can "
                                               "do this: open Tailscale on it and set up Subnet Router."));
        return;
    }
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("homeDevicePicker"));
    dialog.setWindowTitle(QStringLiteral("Choose the device at home"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* list = new QListWidget(&dialog);
    list->setObjectName(QStringLiteral("homeDeviceList"));
    for (const HomeDeviceOption& device : devices) {
        list->addItem(describe(device));
    }
    list->setCurrentRow(preferredHomeDevice(devices, hostEdit_->text().trimmed()));
    layout->addWidget(list);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(list, &QListWidget::itemDoubleClicked, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() == QDialog::Accepted && list->currentRow() >= 0) {
        applyHomeDevice(devices[static_cast<std::size_t>(list->currentRow())]);
    }
}

void ProfileEditorDialog::applyMoonlightApp(const QString& app) {
    appEdit_->setText(app.trimmed());
}

void ProfileEditorDialog::chooseMoonlightApp() {
    // Only reads Moonlight's own settings file; nothing is written or sent.
    const MoonlightReadResult read = moonlightReader_ ? moonlightReader_() : readMoonlightFile();
    if (!read.ok) {
        showingMoonlightPickerFeedback_ = true;
        clientTestLabel_->setText(read.error.isEmpty() ? QStringLiteral("Moonlight's settings could not be read.") : read.error);
        return;
    }
    bool matched = false;
    const std::vector<MoonlightAppChoice> choices = moonlightAppChoices(read.hosts, hostEdit_->text(), nameEdit_->text(), &matched);
    if (choices.empty()) {
        showingMoonlightPickerFeedback_ = true;
        clientTestLabel_->setText(QStringLiteral("Moonlight has no saved apps yet. Open Moonlight and connect to the computer "
                                                 "once, or type the app's name."));
        return;
    }

    if (showingMoonlightPickerFeedback_) {
        clientTestLabel_->clear();
        showingMoonlightPickerFeedback_ = false;
    }
    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("moonlightAppPicker"));
    dlg.setWindowTitle(QStringLiteral("Choose from Moonlight"));
    auto* layout = new QVBoxLayout(&dlg);
    layout->addWidget(new QLabel(matched ? QStringLiteral("Apps Moonlight has saved for this computer:")
                                         : QStringLiteral("Moonlight knows no computer at this address or with this name; "
                                                          "these are all the apps it has saved:"),
                                 &dlg));
    auto* list = new QListWidget(&dlg);
    list->setObjectName(QStringLiteral("moonlightAppList"));
    int current = -1;  // the app already in the field, if Moonlight lists it
    for (const MoonlightAppChoice& choice : choices) {
        auto* item = new QListWidgetItem(matched ? choice.app : QStringLiteral("%1 — %2").arg(choice.app, choice.host), list);
        item->setData(Qt::UserRole, choice.app);
        if (current < 0 && choice.app.compare(appEdit_->text().trimmed(), Qt::CaseInsensitive) == 0) current = list->count() - 1;
    }
    current = std::max(current, 0);
    list->setCurrentRow(current);
    connect(list, &QListWidget::itemDoubleClicked, &dlg, &QDialog::accept);
    layout->addWidget(list);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    layout->addWidget(buttons);
    if (dlg.exec() == QDialog::Accepted && list->currentItem()) {
        applyMoonlightApp(list->currentItem()->data(Qt::UserRole).toString());
    }
}

void ProfileEditorDialog::chooseTailscale() {
    chooseTailscaleButton_->setEnabled(false);
    TailscaleReader* reader = tailscaleReaderFactory_ ? tailscaleReaderFactory_(this) : nullptr;
    if (!reader) {
        chooseTailscaleButton_->setEnabled(true);
        const QString msg = QStringLiteral("Tailscale reader is not available");
        if (isVisible()) {
            QMessageBox::information(this, QStringLiteral("Tailscale"), msg);
        }
        showingTailscalePickerFeedback_ = true;
        checkTestLabel_->setText(msg);
        return;
    }
    connect(reader, &TailscaleReader::finished, this, [this, reader](TailscaleStatus status) {
        chooseTailscaleButton_->setEnabled(true);
        reader->deleteLater();
        QString errorMsg;
        if (!status.available) {
            errorMsg = status.error.isEmpty() ? QStringLiteral("Tailscale is not available") : status.error;
        } else if (!status.running()) {
            errorMsg = QStringLiteral("Tailscale is not running (state: %1)").arg(status.backendState);
        } else if (status.peers.empty()) {
            errorMsg = QStringLiteral("No Tailscale peers found");
        }
        if (!errorMsg.isEmpty()) {
            if (isVisible()) {
                QMessageBox::information(this, QStringLiteral("Tailscale"), errorMsg);
            }
            showingTailscalePickerFeedback_ = true;
            checkTestLabel_->setText(errorMsg);
            return;
        }

        if (showingTailscalePickerFeedback_) {
            checkTestLabel_->clear();
            showingTailscalePickerFeedback_ = false;
        }
        QDialog dlg(this);
        dlg.setWindowTitle(QStringLiteral("Choose Tailscale Computer"));
        auto* layout = new QVBoxLayout(&dlg);
        auto* list = new QListWidget(&dlg);
        for (std::size_t i = 0; i < status.peers.size(); ++i) {
            const auto& peer = status.peers[i];
            const QString onlineStr = peer.online ? QStringLiteral("online") : QStringLiteral("offline");
            const QString itemText = QStringLiteral("%1 — %2 (%3)")
                                         .arg(peer.displayName(), preferredTailscaleHost(peer), onlineStr);
            auto* item = new QListWidgetItem(itemText, list);
            item->setData(Qt::UserRole, static_cast<int>(i));
        }
        if (list->count() > 0) list->setCurrentRow(0);
        connect(list, &QListWidget::itemDoubleClicked, &dlg, &QDialog::accept);
        layout->addWidget(list);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        layout->addWidget(buttons);
        if (dlg.exec() == QDialog::Accepted && list->currentItem()) {
            const int idx = list->currentItem()->data(Qt::UserRole).toInt();
            if (idx >= 0 && idx < static_cast<int>(status.peers.size())) {
                applyTailscalePeer(status.peers[static_cast<std::size_t>(idx)]);
            }
        }
    });
    reader->start();
}

void ProfileEditorDialog::testCheck() {
    showingTailscalePickerFeedback_ = false;
    QString error;
    const auto profile = collect(&error);
    if (!profile) {
        checkTestLabel_->setText(error);
        return;
    }
    checkTestLabel_->setText(QStringLiteral("Checking…"));
    Probe* probe = makeProbe(profile->check, this);
    connect(probe, &Probe::finished, this, [this, probe](const ProbeResult& result) {
        probe->deleteLater();
        showingTailscalePickerFeedback_ = false;
        checkTestLabel_->setText(result.ready() ? QStringLiteral("Ready: %1 (%2 ms)").arg(result.detail).arg(result.elapsedMs)
                                                : QStringLiteral("Not ready: %1 (%2)").arg(statusName(result.status), result.detail));
    });
    probe->start();
}

void ProfileEditorDialog::findClient() {
    showingMoonlightPickerFeedback_ = false;
    QString error;
    const auto profile = collect(&error);
    if (!profile) {
        clientTestLabel_->setText(error);
        return;
    }
    const LaunchResolution resolution = resolveLaunch(profile->client, profile->check.host);
    if (!resolution.plan) {
        clientTestLabel_->setText(resolution.error);
        return;
    }
    clientTestLabel_->setText(resolution.plan->openBundle
                                  ? QStringLiteral("Found. Would open %1").arg(resolution.plan->program)
                                  : QStringLiteral("Found. Would run %1").arg(describeCommand(resolution.plan->program, resolution.plan->arguments)));
}

void ProfileEditorDialog::browseClient() {
    const QString start = clientPathEdit_->text().isEmpty() ? QStringLiteral("/Applications") : clientPathEdit_->text();
    const QString chosen = QFileDialog::getOpenFileName(this, QStringLiteral("Choose the application"), start,
                                                        QStringLiteral("Applications (*.app);;All files (*)"));
    if (!chosen.isEmpty()) clientPathEdit_->setText(chosen);
}

}  // namespace wakedeck::app
