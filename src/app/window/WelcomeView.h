// WelcomeView: what the window shows without any computer. Normally a welcome
// with the two ways to begin; when the saved computers could not be read, that
// is explained instead, in plain words, and nothing is offered that could change
// the file.
#pragma once

#include "Look.h"

namespace wakedeck::app {

class ActionButton;

class WelcomeView final : public QWidget {
    Q_OBJECT
public:
    explicit WelcomeView(QWidget* parent = nullptr);
    void showWelcome(const QString& message);  // `message`: about the saved computers, usually empty
    // `newer`: a newer WakeDeck wrote the file. `why` is the exact reason, shown small.
    void showRefusal(bool newer, const QString& path, const QString& why);

signals:
    void setUpRequested();
    void importRequested();
    void exampleRequested();
    void latestVersionRequested();
    void revealRequested();
    void retryRequested();

private:
    GlyphWidget* warning_ = nullptr;
    QLabel* title_ = nullptr;
    QLabel* text_ = nullptr;
    QLabel* message_ = nullptr;
    ElidedLabel* path_ = nullptr;
    QWidget* buttons_ = nullptr;
    QWidget* refusalButtons_ = nullptr;
    ActionButton* latest_ = nullptr;
    ActionButton* retry_ = nullptr;
};

}  // namespace wakedeck::app
