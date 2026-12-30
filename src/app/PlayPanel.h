// PlayPanel: the part of the window about playing. It asks what to do about an
// app that is already open on the PC, and shows the check after playing with
// Quit now, or Moonlight's log after a very short session. Hidden while there is
// nothing to say. It draws the controller's state and passes the answers on.
#pragma once

#include <QFrame>
#include <QString>
#include <functional>

class QLabel;
class QPushButton;

namespace wakedeck::app {

class RunController;

class PlayPanel final : public QFrame {
    Q_OBJECT
public:
    explicit PlayPanel(RunController* runs, QWidget* parent = nullptr);

    // Shows a file or folder to the user; the default lets the system open it.
    using Opener = std::function<void(const QString& path)>;
    void setOpener(Opener opener) { opener_ = std::move(opener); }

private:
    void draw();
    QPushButton* addButton(const QString& name, const QString& text, std::function<void()> action);

    RunController* runs_;
    Opener opener_;
    QLabel* text_ = nullptr;
    QPushButton* resume_ = nullptr;
    QPushButton* openRequested_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QPushButton* quitNow_ = nullptr;
    QPushButton* stayOpen_ = nullptr;
    QPushButton* showLog_ = nullptr;
};

}  // namespace wakedeck::app
