// SetupPages: the four pages of the setup assistant. A page shows what it is
// given and says what was answered; finding things out is SetupAssistant's job.
#pragma once

#include <QString>
#include <QStringList>
#include <QWidget>
#include <optional>
#include <vector>

#include "engine/ComputerSetup.h"

class QButtonGroup;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QRadioButton;
class QVBoxLayout;

namespace wakedeck::app {

class CommandFields;

class SetupPage : public QWidget {
    Q_OBJECT
public:
    using QWidget::QWidget;
    virtual QString title() const = 0;
    virtual QString problem() const { return QString(); }  // empty: complete, otherwise what to do first
    virtual QWidget* firstField() const = 0;
    virtual QWidget* problemField() const { return firstField(); }  // where to correct the problem

signals:
    void edited();  // an answer changed, so an earlier complaint may be out of date
};

// 1: which PC.
class ComputerPage final : public SetupPage {
    Q_OBJECT
public:
    explicit ComputerPage(QStringList takenNames, QWidget* parent = nullptr);
    QString title() const override { return QStringLiteral("Which PC do you want to play on?"); }
    QString problem() const override;
    QWidget* firstField() const override;
    QWidget* problemField() const override;

    // Keeps the selected computer and the typed name when the list grows.
    void setChoices(std::vector<ComputerChoice> choices);
    void setNote(const QString& text);  // why something is missing from the list; may be empty
    std::optional<ComputerChoice> computer(QString* error = nullptr) const;
    QString name() const;

private:
    const ComputerChoice* selected() const;  // nullptr: "Another computer"
    void onSelectionChanged();

    QStringList takenNames_;
    std::vector<ComputerChoice> choices_;
    bool filling_ = false;
    bool chosenByUser_ = false;
    bool nameTyped_ = false;
    QListWidget* list_ = nullptr;
    QLabel* note_ = nullptr;
    QWidget* addressRow_ = nullptr;
    QLineEdit* addressEdit_ = nullptr;
    QLineEdit* nameEdit_ = nullptr;
};

// 2: how to wake it.
class WakePage final : public SetupPage {
    Q_OBJECT
public:
    enum class MacSource { Unknown, Looking, Moonlight, Network, Unverified };

    explicit WakePage(QWidget* parent = nullptr);
    QString title() const override { return QStringLiteral("How should WakeDeck wake it?"); }
    QString problem() const override;
    QWidget* firstField() const override;
    QWidget* problemField() const override;

    void reset(const QString& localAddress);  // another PC was picked: forget the answers that belong to the last one
    void setMac(const std::optional<MacAddress>& mac, MacSource source);  // never over something typed
    void setHomeDevices(std::vector<HomeDeviceOption> devices, bool tailscaleConnected);
    void setLookingForDevices();
    // Called only before the page is shown for a new computer.
    void suggest(SetupAnswers::Wake wake);

    SetupAnswers::Wake wake() const;
    std::optional<MacAddress> mac() const;
    std::optional<HomeDeviceOption> homeDevice() const;
    QString program() const;
    QStringList arguments() const;

signals:
    void lookAgainRequested();

private:
    QRadioButton* addWay(QVBoxLayout* layout, SetupAnswers::Wake wake, const char* name, const QString& text, const QString& hint);
    void buildHomePanel();
    void buildMacPanel();
    void showPanels();

    QButtonGroup* ways_ = nullptr;
    QString localAddress_;
    bool macTyped_ = false;
    std::vector<HomeDeviceOption> devices_;
    QWidget* homePanel_ = nullptr;
    QListWidget* deviceList_ = nullptr;
    QLabel* deviceHelp_ = nullptr;
    QPushButton* lookAgainButton_ = nullptr;
    CommandFields* command_ = nullptr;
    QWidget* macPanel_ = nullptr;
    QLineEdit* macEdit_ = nullptr;
    QLabel* macNote_ = nullptr;
};

// 3: what to open.
class OpenPage final : public SetupPage {
    Q_OBJECT
public:
    explicit OpenPage(QWidget* parent = nullptr);
    QString title() const override { return QStringLiteral("What should open when the PC is ready?"); }
    QWidget* firstField() const override;

    void setComputer(const ComputerChoice& computer);
    QString app() const;  // empty: only open Moonlight

private:
    QListWidget* list_ = nullptr;
    QLabel* note_ = nullptr;
};

// 4: does it work.
class ProvePage final : public SetupPage {
    Q_OBJECT
public:
    explicit ProvePage(QWidget* parent = nullptr);
    QString title() const override { return QStringLiteral("Try it out"); }
    QWidget* firstField() const override;

    void setProfile(const Profile& profile);  // what is about to be added, and which tests make sense
    void setCheck(const QString& text, bool checking);
    void setWakeTest(const QString& text, bool running);

signals:
    void checkRequested();
    void wakeTestRequested();
    void stopRequested();

private:
    QLabel* summary_ = nullptr;
    QLabel* checkLabel_ = nullptr;
    QPushButton* checkButton_ = nullptr;
    QWidget* wakeBox_ = nullptr;
    QLabel* wakeLabel_ = nullptr;
    QPushButton* wakeButton_ = nullptr;
    QPushButton* stopButton_ = nullptr;
};

}  // namespace wakedeck::app
