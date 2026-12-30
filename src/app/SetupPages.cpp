#include "SetupPages.h"

#include <QButtonGroup>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

#include "CommandFields.h"

namespace wakedeck::app {
namespace {

constexpr int kIndent = 24;  // what belongs to a radio button starts under its text

QLabel* newText(QWidget* parent, const QString& text = QString(), const char* name = nullptr) {
    auto* label = new QLabel(text, parent);
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    if (name) label->setObjectName(QLatin1String(name));
    return label;
}

QVBoxLayout* newPageLayout(QWidget* page) {
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);
    return layout;
}

QListWidget* newList(QWidget* parent, const char* name, const QString& accessibleName) {
    auto* list = new QListWidget(parent);
    list->setObjectName(QLatin1String(name));
    list->setAccessibleName(accessibleName);
    list->setWordWrap(true);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    return list;
}

// What a computer offered by Moonlight or Tailscale is recognised by when the
// list is filled again. Its address can change then: Tailscale's is preferred.
bool sameComputer(const ComputerChoice& a, const ComputerChoice& b) {
    return a.inMoonlight == b.inMoonlight && a.name == b.name;
}

}  // namespace

// ---- 1: which PC -------------------------------------------------------------

ComputerPage::ComputerPage(QStringList takenNames, QWidget* parent) : SetupPage(parent), takenNames_(std::move(takenNames)) {
    auto* layout = newPageLayout(this);
    list_ = newList(this, "computerList", QStringLiteral("Computers found"));
    list_->setMinimumHeight(150);
    list_->setSpacing(4);  // two lines each: keep the computers apart
    layout->addWidget(list_, 1);
    note_ = newText(this, QString(), "computerNote");
    note_->hide();
    layout->addWidget(note_);

    addressRow_ = new QWidget(this);
    auto* addressLayout = newPageLayout(addressRow_);
    auto* addressLabel = new QLabel(QStringLiteral("&Address of the PC:"), addressRow_);
    addressEdit_ = new QLineEdit(addressRow_);
    addressEdit_->setObjectName(QStringLiteral("addressEdit"));
    addressEdit_->setPlaceholderText(QStringLiteral("for example 192.168.1.10 or gaming-pc.local"));
    addressLabel->setBuddy(addressEdit_);
    addressLayout->addWidget(addressLabel);
    addressLayout->addWidget(addressEdit_);
    addressLayout->addWidget(newText(addressRow_, QStringLiteral("Use the address you would type into Moonlight to add the PC.")));
    layout->addWidget(addressRow_);

    auto* nameLabel = new QLabel(QStringLiteral("&Name to show in WakeDeck:"), this);
    nameEdit_ = new QLineEdit(this);
    nameEdit_->setObjectName(QStringLiteral("nameEdit"));
    nameEdit_->setPlaceholderText(QStringLiteral("for example Living Room PC"));
    nameLabel->setBuddy(nameEdit_);
    layout->addWidget(nameLabel);
    layout->addWidget(nameEdit_);

    connect(nameEdit_, &QLineEdit::textEdited, this, [this](const QString& text) { nameTyped_ = !text.trimmed().isEmpty(); });
    connect(nameEdit_, &QLineEdit::textEdited, this, &SetupPage::edited);
    connect(addressEdit_, &QLineEdit::textEdited, this, &SetupPage::edited);
    connect(list_, &QListWidget::currentRowChanged, this, [this](int) {
        if (filling_) return;  // while the list is being filled, the selection is not the user's
        chosenByUser_ = true;
        onSelectionChanged();
        emit edited();
    });
    setChoices({});
}

QWidget* ComputerPage::firstField() const {
    return list_;
}

QWidget* ComputerPage::problemField() const {
    return computer() ? nameEdit_ : addressEdit_;
}

const ComputerChoice* ComputerPage::selected() const {
    const int row = list_->currentRow();
    return row >= 0 && row < static_cast<int>(choices_.size()) ? &choices_[static_cast<std::size_t>(row)] : nullptr;
}

void ComputerPage::setChoices(std::vector<ComputerChoice> choices) {
    const ComputerChoice* before = selected();
    const std::optional<ComputerChoice> keep = before ? std::make_optional(*before) : std::nullopt;
    // "Another computer" was chosen on purpose, or an address is being typed.
    const bool typing = !before && (chosenByUser_ || !addressEdit_->text().isEmpty());
    filling_ = true;
    choices_ = std::move(choices);
    list_->clear();
    int row = choices_.empty() || typing ? static_cast<int>(choices_.size()) : 0;
    for (std::size_t i = 0; i < choices_.size(); ++i) {
        list_->addItem(choices_[i].name + QLatin1Char('\n') + describe(choices_[i]));
        if (keep && sameComputer(*keep, choices_[i])) row = static_cast<int>(i);
    }
    list_->addItem(QStringLiteral("Another computer\nEnter its address yourself"));
    list_->setCurrentRow(row);
    filling_ = false;
    onSelectionChanged();
}

void ComputerPage::onSelectionChanged() {
    const ComputerChoice* computer = selected();
    addressRow_->setVisible(!computer);
    if (!nameTyped_) nameEdit_->setText(computer ? computer->name : QString());
}

void ComputerPage::setNote(const QString& text) {
    note_->setText(text);
    note_->setVisible(!text.isEmpty());
}

std::optional<ComputerChoice> ComputerPage::computer(QString* error) const {
    if (const ComputerChoice* choice = selected()) return *choice;
    QString ignored;
    auto typed = choiceFromTypedAddress(addressEdit_->text(), error ? error : &ignored);
    if (typed) typed->name = name();
    return typed;
}

QString ComputerPage::name() const {
    return nameEdit_->text().trimmed();
}

QString ComputerPage::problem() const {
    QString error;
    if (!computer(&error)) return error;
    if (name().isEmpty()) return QStringLiteral("Give the PC a name.");
    for (const QString& taken : takenNames_) {
        if (sameProfileName(taken, name())) {
            return QStringLiteral("WakeDeck already has a computer called \"%1\". Choose another name.").arg(taken);
        }
    }
    return QString();
}

// ---- 2: how to wake it ---------------------------------------------------------

WakePage::WakePage(QWidget* parent) : SetupPage(parent) {
    using Wake = SetupAnswers::Wake;
    ways_ = new QButtonGroup(this);
    auto* layout = newPageLayout(this);
    addWay(layout, Wake::ThisNetwork, "wayThisNetwork", QStringLiteral("From this network"),
           QStringLiteral("For playing at home, with the Mac and the PC on the same home network."));
    addWay(layout, Wake::HomeDevice, "wayHomeDevice", QStringLiteral("Through a device at home"),
           QStringLiteral("For playing from anywhere. A device that is always on at home, such as an Apple TV with Tailscale, "
                          "passes the wake request on. It works at home too."));
    buildHomePanel();
    layout->addWidget(homePanel_);
    buildMacPanel();
    addWay(layout, Wake::Command, "wayCommand", QStringLiteral("With my own command"),
           QStringLiteral("For people who already have a program or script that wakes the PC."));
    command_ = new CommandFields(QStringLiteral("setup"), false, this);
    command_->layout()->setContentsMargins(kIndent, 0, 0, 0);
    layout->addWidget(command_);
    addWay(layout, Wake::AlwaysOn, "wayAlwaysOn", QStringLiteral("It is always on"),
           QStringLiteral("WakeDeck only checks that the PC answers, then opens Moonlight."));
    layout->addWidget(macPanel_);
    layout->addStretch();
    connect(ways_, &QButtonGroup::idToggled, this, [this](int, bool on) {
        if (!on) return;
        showPanels();
        emit edited();
    });
    connect(command_, &CommandFields::edited, this, &SetupPage::edited);
    suggest(Wake::ThisNetwork);
    showPanels();
}

QRadioButton* WakePage::addWay(QVBoxLayout* layout, SetupAnswers::Wake wake, const char* name, const QString& text,
                               const QString& hint) {
    auto* button = new QRadioButton(text, this);
    button->setObjectName(QLatin1String(name));
    button->setAccessibleDescription(hint);
    ways_->addButton(button, static_cast<int>(wake));
    layout->addWidget(button);
    QLabel* label = newText(this, hint);
    label->setContentsMargins(kIndent, 0, 0, 0);
    layout->addWidget(label);
    return button;
}

void WakePage::buildHomePanel() {
    homePanel_ = new QWidget(this);
    auto* layout = newPageLayout(homePanel_);
    layout->setContentsMargins(kIndent, 0, 0, 0);
    deviceList_ = newList(homePanel_, "deviceList", QStringLiteral("Devices at home"));
    deviceList_->setFixedHeight(72);
    layout->addWidget(deviceList_);
    deviceHelp_ = newText(homePanel_, QString(), "deviceHelp");
    layout->addWidget(deviceHelp_);
    lookAgainButton_ = new QPushButton(QStringLiteral("Look Again"), homePanel_);
    lookAgainButton_->setObjectName(QStringLiteral("lookAgainButton"));
    lookAgainButton_->setAutoDefault(false);
    layout->addWidget(lookAgainButton_, 0, Qt::AlignLeft);
    connect(lookAgainButton_, &QPushButton::clicked, this, &WakePage::lookAgainRequested);
}

void WakePage::buildMacPanel() {
    macPanel_ = new QWidget(this);
    auto* layout = newPageLayout(macPanel_);
    layout->setContentsMargins(0, 8, 0, 0);
    auto* label = new QLabel(QStringLiteral("Address of the PC's &network card (MAC address):"), macPanel_);
    macEdit_ = new QLineEdit(macPanel_);
    macEdit_->setObjectName(QStringLiteral("macEdit"));
    macEdit_->setPlaceholderText(QStringLiteral("00:00:5E:00:53:2A"));
    label->setBuddy(macEdit_);
    layout->addWidget(label);
    layout->addWidget(macEdit_);
    macNote_ = newText(macPanel_, QString(), "macNote");
    layout->addWidget(macNote_);
    connect(macEdit_, &QLineEdit::textEdited, this, [this](const QString& text) { macTyped_ = !text.trimmed().isEmpty(); });
    connect(macEdit_, &QLineEdit::textEdited, this, &SetupPage::edited);
}

void WakePage::showPanels() {
    const auto way = wake();
    homePanel_->setVisible(way == SetupAnswers::Wake::HomeDevice);
    command_->setVisible(way == SetupAnswers::Wake::Command);
    macPanel_->setVisible(way == SetupAnswers::Wake::ThisNetwork || way == SetupAnswers::Wake::HomeDevice);
}

QWidget* WakePage::firstField() const {
    return ways_->checkedButton();
}

QWidget* WakePage::problemField() const {
    if (wake() == SetupAnswers::Wake::Command) return command_->firstField();
    if (wake() == SetupAnswers::Wake::HomeDevice && !homeDevice()) return lookAgainButton_;
    return macEdit_;
}

void WakePage::reset(const QString& localAddress) {
    localAddress_ = localAddress;
    deviceList_->setCurrentRow(preferredHomeDevice(devices_, localAddress_));
    const auto device = homeDevice();
    const bool suitable = device && device->online != false &&
                          (localAddress.isEmpty() || device->prefixLength == 0 || device->covers(localAddress));
    suggest(suitable ? SetupAnswers::Wake::HomeDevice : SetupAnswers::Wake::ThisNetwork);
    command_->setCommand(QString(), {}, WakeRoute::kDefaultTimeoutSeconds);
    macTyped_ = false;
    macEdit_->clear();
    setMac(std::nullopt, MacSource::Unknown);
}

void WakePage::setMac(const std::optional<MacAddress>& mac, MacSource source) {
    if (macTyped_) return;
    macEdit_->setText(mac ? QString::fromStdString(mac->toString()) : QString());
    switch (source) {
    case MacSource::Looking: macNote_->setText(QStringLiteral("Looking for it on your network…")); break;
    case MacSource::Moonlight:
    case MacSource::Network:
        macNote_->setText((source == MacSource::Moonlight ? QStringLiteral("Saved by Moonlight. ")
                                                          : QStringLiteral("Sunshine answered at this address. ")) +
                          QStringLiteral("If the PC uses both Ethernet and Wi-Fi, check that this is the Ethernet address."));
        break;
    case MacSource::Unverified:
        macNote_->setText(QStringLiteral("This Mac lists this address for the device at %1 on the current network. "
                                         "Compare it with the PC's Ethernet MAC address. It could be a different device.")
                              .arg(localAddress_));
        break;
    case MacSource::Unknown:
        macNote_->setText(QStringLiteral("The wake request is addressed to this number, so that only your PC wakes up. To find it on "
                                         "the PC, open Settings, then Network & internet, then Ethernet, and look for \"Physical "
                                         "address (MAC)\"."));
        break;
    }
}

void WakePage::setLookingForDevices() {
    deviceList_->hide();
    deviceHelp_->show();
    deviceHelp_->setText(QStringLiteral("Looking for devices…"));
    lookAgainButton_->setEnabled(false);
}

void WakePage::setHomeDevices(std::vector<HomeDeviceOption> devices, bool tailscaleConnected) {
    const auto before = homeDevice();
    devices_ = std::move(devices);
    deviceList_->clear();
    int row = preferredHomeDevice(devices_, localAddress_);
    for (std::size_t i = 0; i < devices_.size(); ++i) {
        deviceList_->addItem(describe(devices_[i]));
        if (before && before->name == devices_[i].name && before->broadcastAddress == devices_[i].broadcastAddress) row = static_cast<int>(i);
    }
    if (!devices_.empty()) deviceList_->setCurrentRow(row);
    deviceList_->setVisible(!devices_.empty());
    deviceHelp_->setVisible(devices_.empty());
    lookAgainButton_->setVisible(devices_.empty());
    lookAgainButton_->setEnabled(true);
    if (!tailscaleConnected) {
        deviceHelp_->setText(QStringLiteral("WakeDeck finds these devices through Tailscale, which is not connected on this Mac. Turn "
                                            "Tailscale on, then look again."));
        return;
    }
    deviceHelp_->setText(QStringLiteral(
        "None found yet. An Apple TV that stays plugged in at home works well: install Tailscale on it, sign in with the account "
        "you use on this Mac, choose Subnet Router, then Advertise New Route, and enter your home network, for example "
        "192.168.1.0/24. Then open Tailscale's admin page in a browser, find the Apple TV under Machines and allow the route under "
        "Edit subnet routes. Another computer that is always on may work too; the test at the end shows whether it does."));
}

void WakePage::suggest(SetupAnswers::Wake wake) {
    ways_->button(static_cast<int>(wake))->setChecked(true);
}

SetupAnswers::Wake WakePage::wake() const {
    return static_cast<SetupAnswers::Wake>(ways_->checkedId());
}

std::optional<MacAddress> WakePage::mac() const {
    const auto mac = MacAddress::parse(macEdit_->text().toStdString());
    return mac && *mac != MacAddress(MacAddress::Bytes{}) ? mac : std::nullopt;
}

std::optional<HomeDeviceOption> WakePage::homeDevice() const {
    const int row = deviceList_->currentRow();
    if (row < 0 || row >= static_cast<int>(devices_.size())) return std::nullopt;
    return devices_[static_cast<std::size_t>(row)];
}

QString WakePage::program() const {
    return command_->program();
}

QStringList WakePage::arguments() const {
    return command_->arguments(nullptr).value_or(QStringList());
}

QString WakePage::problem() const {
    const auto way = wake();
    if (way == SetupAnswers::Wake::AlwaysOn) return QString();
    if (way == SetupAnswers::Wake::Command) return command_->problem();
    if (way == SetupAnswers::Wake::HomeDevice && !homeDevice()) {
        return QStringLiteral("There is no device to choose yet. Set one up as described above, or choose another way for now: you "
                              "can change it later.");
    }
    if (mac()) return QString();
    return macEdit_->text().trimmed().isEmpty()
               ? QStringLiteral("Enter the address of the PC's network card. The text under the field says where to find it.")
               : QStringLiteral("The network card address needs twelve digits or letters from A to F, for example 00:00:5E:00:53:2A.");
}

// ---- 3: what to open -----------------------------------------------------------

OpenPage::OpenPage(QWidget* parent) : SetupPage(parent) {
    auto* layout = newPageLayout(this);
    layout->addWidget(newText(this, QStringLiteral("Desktop shows the PC's whole screen, and you can start any game from there.")));
    list_ = newList(this, "openList", QStringLiteral("What to open"));
    list_->setMinimumHeight(150);
    layout->addWidget(list_, 1);
    note_ = newText(this, QString(), "openNote");
    layout->addWidget(note_);
}

QWidget* OpenPage::firstField() const {
    return list_;
}

void OpenPage::setComputer(const ComputerChoice& computer) {
    list_->clear();
    const auto add = [this](const QString& text, const QString& app) {
        auto* item = new QListWidgetItem(text, list_);
        item->setData(Qt::UserRole, app);
        return list_->count() - 1;
    };
    // Sunshine offers Desktop unless somebody removed it; Moonlight's own list knows better.
    QStringList apps = computer.apps;
    if (apps.isEmpty()) apps << QStringLiteral("Desktop");
    int desktop = -1;
    for (const QString& app : std::as_const(apps)) {
        const bool isDesktop = app.compare(QStringLiteral("Desktop"), Qt::CaseInsensitive) == 0;
        if (isDesktop && desktop < 0) desktop = list_->count();
        add(app, app);
    }
    const int justOpen = add(QStringLiteral("Just open Moonlight, I will choose there"), QString());
    list_->setCurrentRow(desktop >= 0 ? desktop : justOpen);

    QString note;
    if (!computer.paired) {
        note = QStringLiteral("Moonlight does not seem to be paired with this PC yet. Before you play for the first time, open "
                              "Moonlight, choose the PC and follow the steps with the PIN.");
    }
    note_->setText(note);
    note_->setVisible(!note.isEmpty());
}

QString OpenPage::app() const {
    const QListWidgetItem* item = list_->currentItem();
    return item ? item->data(Qt::UserRole).toString() : QString();
}

// ---- 4: try it out -------------------------------------------------------------

ProvePage::ProvePage(QWidget* parent) : SetupPage(parent) {
    auto* layout = newPageLayout(this);
    summary_ = newText(this, QString(), "setupSummary");
    layout->addWidget(summary_);

    auto* checkBox = new QGroupBox(QStringLiteral("Does the PC answer now?"), this);
    auto* checkLayout = new QVBoxLayout(checkBox);
    checkLabel_ = newText(checkBox, QString(), "setupCheckLabel");
    checkButton_ = new QPushButton(QStringLiteral("Check Again"), checkBox);
    checkButton_->setObjectName(QStringLiteral("setupCheckButton"));
    checkButton_->setAutoDefault(false);
    checkLayout->addWidget(checkLabel_);
    checkLayout->addWidget(checkButton_, 0, Qt::AlignLeft);
    layout->addWidget(checkBox);

    wakeBox_ = new QGroupBox(QStringLiteral("Does waking it work? (optional)"), this);
    auto* wakeLayout = new QVBoxLayout(wakeBox_);
    wakeLabel_ = newText(wakeBox_, QString(), "setupWakeLabel");
    wakeButton_ = new QPushButton(QStringLiteral("Test Waking"), wakeBox_);
    wakeButton_->setObjectName(QStringLiteral("setupWakeButton"));
    wakeButton_->setAutoDefault(false);
    stopButton_ = new QPushButton(QStringLiteral("Stop the Test"), wakeBox_);
    stopButton_->setObjectName(QStringLiteral("setupStopButton"));
    stopButton_->setAutoDefault(false);
    wakeLayout->addWidget(wakeLabel_);
    wakeLayout->addWidget(wakeButton_, 0, Qt::AlignLeft);
    wakeLayout->addWidget(stopButton_, 0, Qt::AlignLeft);
    layout->addWidget(wakeBox_);
    layout->addStretch();
    connect(checkButton_, &QPushButton::clicked, this, &ProvePage::checkRequested);
    connect(wakeButton_, &QPushButton::clicked, this, &ProvePage::wakeTestRequested);
    connect(stopButton_, &QPushButton::clicked, this, &ProvePage::stopRequested);
}

QWidget* ProvePage::firstField() const {
    return checkButton_;
}

void ProvePage::setProfile(const Profile& profile) {
    QString way = QStringLiteral("no, it is always on");
    if (profile.wake && profile.wake->method == WakeMethod::Command) {
        way = QStringLiteral("with your own command");
    } else if (profile.wake) {
        way = profile.wake->homeDevice.isEmpty() ? QStringLiteral("from this network")
                                                 : QStringLiteral("through %1").arg(profile.wake->homeDevice);
    }
    const QString opens = profile.client.streams() ? profile.client.appName : QStringLiteral("Moonlight");
    summary_->setText(QStringLiteral("%1\nCheck %2 on port %3\nWaking it: %4\nOpens: %5")
                          .arg(profile.name, profile.check.host, QString::number(profile.check.port), way, opens));
    wakeBox_->setVisible(profile.wake.has_value());
    setWakeTest(QStringLiteral("Put the PC to sleep and wait half a minute. The test checks twice before sending a wake "
                               "request, then times the reply. It leaves Moonlight closed."),
                false);
}

void ProvePage::setCheck(const QString& text, bool checking) {
    checkLabel_->setText(text);
    checkButton_->setEnabled(!checking);
}

void ProvePage::setWakeTest(const QString& text, bool running) {
    wakeLabel_->setText(text);
    auto* show = running ? stopButton_ : wakeButton_;
    auto* hide = running ? wakeButton_ : stopButton_;
    show->show();
    if (hide->hasFocus()) show->setFocus();
    hide->hide();
    checkButton_->setEnabled(!running);
}

}  // namespace wakedeck::app
