#include "RunDialogs.h"

#include <QAction>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QTextBrowser>
#include <QVBoxLayout>

#include "RunController.h"
#include "UpdateService.h"
#include "window/Look.h"

namespace wakedeck::app {
namespace {

// All names, check results and command output are data, including anything
// between angle brackets. Only our own headings are formatted.
struct Report : QDialog {
    QLabel* headline;
    QTextBrowser* body;
    QVBoxLayout* layout;
    QDialogButtonBox* buttons;

    Report(QWidget* parent, const QString& title) : QDialog(parent) {
        setWindowTitle(title);
        resize(620, 480);
        layout = new QVBoxLayout(this);
        layout->setSpacing(12);
        headline = new QLabel(this);
        headline->setTextFormat(Qt::PlainText);
        headline->setWordWrap(true);
        makeHeading(headline, 2);
        layout->addWidget(headline);
        body = new QTextBrowser(this);
        body->setAccessibleName(title);
        body->setOpenLinks(false);
        layout->addWidget(body, 1);
        buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        layout->addWidget(buttons);
    }
};

QString readinessText(const std::vector<ReadinessItem>& items) {
    QString text;
    for (auto state : {ReadinessState::Attention, ReadinessState::Unknown, ReadinessState::Good}) {
        const QString label = state == ReadinessState::Good ? QStringLiteral("OK")
                              : state == ReadinessState::Attention ? QStringLiteral("Check")
                                                                   : QStringLiteral("Unknown");
        for (const auto& item : items) {
            if (item.state != state) continue;
            text += QStringLiteral("<p><b>%1 &nbsp;·&nbsp; %2</b><br>%3").arg(label, item.title.toHtmlEscaped(), item.detail.toHtmlEscaped());
            if (!item.advice.isEmpty()) text += QStringLiteral("<br>") + item.advice.toHtmlEscaped();
            text += QStringLiteral("</p>");
        }
    }
    return text;
}

}  // namespace

void showReadiness(QWidget* parent, RunController& runs, Profile profile) {
    Report report(parent, QStringLiteral("Ready to Leave — %1").arg(profile.name));
    report.setObjectName(QStringLiteral("readinessDialog"));
    auto* testButton = report.buttons->addButton(QStringLiteral("Start wake test"), QDialogButtonBox::ActionRole);
    testButton->setObjectName(QStringLiteral("startWakeTest"));
    testButton->setAutoDefault(false);
    testButton->setVisible(profile.wake.has_value());
    auto* refresh = report.buttons->addButton(QStringLiteral("Check again"), QDialogButtonBox::ActionRole);
    auto* hint = new QLabel(QStringLiteral("For a real wake test, put the PC to sleep first. WakeDeck will try to wake it, then check again "
                                          "three minutes after it answers. Moonlight stays closed."), &report);
    hint->setWordWrap(true);
    hint->setVisible(profile.wake.has_value());
    report.layout->insertWidget(2, hint);
    auto check = [&] {
        report.headline->setText(QStringLiteral("Checking without waking the PC…"));
        report.body->clear();
        refresh->setEnabled(false);
        testButton->setEnabled(false);
        auto* read = runs.newReadinessCheck(profile, &report);
        QObject::connect(read, &ReadinessCheck::finished, &report, [&, read](const std::vector<ReadinessItem>& items) {
            read->deleteLater();
            report.headline->setText(summarizeReadiness(items));
            report.body->setHtml(readinessText(items));
            testButton->setEnabled(true);
            refresh->setEnabled(true);
        });
        read->start();
    };
    QObject::connect(refresh, &QPushButton::clicked, &report, check);
    QObject::connect(testButton, &QPushButton::clicked, &report, [&] {
        QString refusal;
        auto* test = runs.newWakeTest(profile, &report, {}, &refusal);
        if (!test) {
            report.headline->setText(QStringLiteral("Could not start the wake test."));
            report.body->setPlainText(refusal.isEmpty() ? QStringLiteral("Wait for the current run to finish.") : refusal);
            return;
        }
        report.body->clear();
        testButton->setEnabled(false);
        refresh->setEnabled(false);
        hint->hide();
        auto* close = report.buttons->button(QDialogButtonBox::Close);
        close->setText(QStringLiteral("Cancel test"));
        QObject::connect(&report, &QDialog::rejected, test, &WakeTest::cancel);
        QObject::connect(test, &WakeTest::stageChanged, &report, [&](WakeTestStage stage, const QString& line) {
            if (stage == WakeTestStage::Finished) return;
            report.headline->setText(line);
            report.body->append(line.toHtmlEscaped());
        });
        QObject::connect(test, &WakeTest::finished, &report, [&, test, close](WakeTestResult, const QString& text) {
            test->deleteLater();
            report.headline->setText(QStringLiteral("Wake test finished"));
            report.body->append(text.toHtmlEscaped());
            close->setText(QStringLiteral("Close"));
            hint->show();
            refresh->setEnabled(true);
            testButton->setEnabled(true);
        });
        test->start();
    });
    check();
    report.exec();
}

void showRecentRuns(QWidget* parent, RunController& runs) {
    Report report(parent, QStringLiteral("Recent Runs"));
    report.setObjectName(QStringLiteral("recentRunsDialog"));
    auto* filter = new QComboBox(&report);
    filter->setAccessibleName(QStringLiteral("Computer"));
    filter->addItem(QStringLiteral("All computers"));
    report.layout->insertWidget(0, filter);
    auto draw = [&] {
        const auto& log = runs.runLog();
        const auto all = log.runs();
        for (const auto& run : all) {
            if (filter->findData(run.computer) < 0) filter->addItem(run.computer, run.computer);
        }
        const QString name = filter->currentData().toString();
        const auto records = name.isEmpty() ? all : log.runs(name);
        report.headline->setText(name.isEmpty() ? QStringLiteral("Last 50 runs on this Mac") : describeReliability(records));
        QString html;
        for (const auto& run : records) {
            html += QStringLiteral("<p><b>%1</b>").arg(formatRun(run).toHtmlEscaped());
            if (!run.summary.isEmpty()) html += QStringLiteral("<br>") + run.summary.toHtmlEscaped();
            html += QStringLiteral("</p>");
        }
        if (records.empty()) report.body->setPlainText(formatRuns(records));
        else report.body->setHtml(html);
    };
    QObject::connect(filter, &QComboBox::currentIndexChanged, &report, draw);
    QObject::connect(&runs, &RunController::runLogChanged, &report, draw);
    draw();
    report.exec();
}

void addUpdateActions(QWidget* parent, QMenu* menu, UpdateService* updates) {
    auto* check = menu->addAction(QStringLiteral("Check for Updates…"), updates, &UpdateService::checkNow);
    check->setObjectName(QStringLiteral("checkForUpdatesAction"));
    check->setMenuRole(QAction::NoRole);
    auto* automatic = menu->addAction(QStringLiteral("Check for Updates Daily"));
    automatic->setObjectName(QStringLiteral("automaticUpdatesAction"));
    automatic->setMenuRole(QAction::NoRole);
    automatic->setCheckable(true);
    automatic->setChecked(updates->automatic());
    automatic->setToolTip(QStringLiteral("Ask GitHub about new releases. Nothing is installed automatically."));
    QObject::connect(automatic, &QAction::toggled, updates, &UpdateService::setAutomatic);
    QObject::connect(updates, &UpdateService::checkingChanged, check, &QAction::setDisabled);
    auto answer = [parent](const UpdateResult& result) {
        auto* box = new QMessageBox(QMessageBox::Information, QStringLiteral("WakeDeck Updates"), result.text,
                                    QMessageBox::Close, parent);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->setTextFormat(Qt::PlainText);
        if (result.status == UpdateStatus::NewerAvailable && isReleasePage(result.page)) {
            auto* open = box->addButton(QStringLiteral("View release"), QMessageBox::ActionRole);
            QObject::connect(open, &QPushButton::clicked, box, [url = result.page] { openInSystem(url); });
        }
        box->open();
    };
    QObject::connect(updates, &UpdateService::answered, parent, answer);
    QObject::connect(updates, &UpdateService::newerFound, parent, answer);
    updates->begin();
}

}  // namespace wakedeck::app
