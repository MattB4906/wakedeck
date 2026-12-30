// Draws the window in its typical states, light and dark, into PNG files, so a
// change to the look can be judged by looking at it:
//
//   QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM=1 wakedeck_window_shots <folder> [part of a name]
//
// The real window is driven by fakes; it is laid out and drawn, but never put
// on the screen (Qt::WA_DontShowOnScreen), and the variable, which this program
// also sets for itself, keeps it out of the Dock. With Qt's native macOS style
// the pictures show the controls as the app does; QT_QPA_PLATFORM=offscreen
// works too, with Qt's own style. Computers and settings live in a temporary
// folder: nothing of the user's is read or written, nothing is sent.
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QSettings>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QTest>
#include <cstdio>

#include "app/MainWindow.h"
#include "app/window/QuestionPanel.h"
#include "app/window/RunHeader.h"
#include "engine/TimingHistory.h"
#include "fake_run.h"

using namespace wakedeck;
using wakedeck::app::MainWindow;

namespace {

// Like FakeWaker and FakeLauncher, with the texts of the real ones.
class ShotWaker final : public Waker {
public:
    explicit ShotWaker(QObject* parent) : Waker(parent) {}
    void start() override {
        QTimer::singleShot(0, this, [this] { emit finished(true, QStringLiteral("10 packets to 192.168.1.255 (ports 9 x5, 7 x5)")); });
    }
};

class ShotLauncher final : public Launcher {
public:
    ShotLauncher(bool ok, QObject* parent) : Launcher(parent), ok_(ok) {}
    QString describe() const override { return QStringLiteral("Moonlight"); }
    void start() override {
        QTimer::singleShot(0, this, [this] {
            emit finished(ok_, ok_ ? QStringLiteral("Launched Moonlight")
                                   : QStringLiteral("Moonlight was not found on this Mac. Install it, or choose where it is."));
        });
    }

private:
    bool ok_;
};

struct Scene {
    std::shared_ptr<Script> script = std::make_shared<Script>();
    std::vector<Profile> computers;
    qint64 learnedMs = 0;       // for every computer
    QString store;              // raw text instead of computers
    QSize size{880, 656};
    bool details = false;
    QString onLaunch;
    std::function<void(MainWindow&)> act;  // brings the window into the state
};

app::RunController::FactoriesFor factoriesOf(const std::shared_ptr<Script>& script) {
    return [script, basic = fakeFactories(script)](const Profile& profile) {
        SessionFactories factories = basic(profile);
        factories.probe = [script](const ProbeTarget&, QObject* parent) -> Probe* {
            const std::size_t index = std::min(static_cast<std::size_t>(script->probesCreated++), script->statuses.size() - 1);
            ProbeResult result;
            result.status = script->statuses[index];
            result.detail = result.ready() ? QStringLiteral("host LIVING-ROOM-PC, state free") : QStringLiteral("no answer within 2000 ms");
            return new FakeProbe(result, 20, parent);
        };
        factories.waker = [](const WakeConfig&, QObject* parent) -> Waker* { return new ShotWaker(parent); };
        factories.launcher = [script](QObject* parent) -> Launcher* { return new ShotLauncher(script->launchOk, parent); };
        return factories;
    };
}

Profile gamingPc(const QString& name) {
    Profile profile = sampleProfile(name, true, false);
    profile.check.host = QStringLiteral("100.64.0.10");
    profile.pollIntervalMs = 400;
    profile.overallTimeoutMs = 120000;
    profile.client.preset = ClientConfig::Preset::Moonlight;
    profile.client.launchMode = QStringLiteral("stream");
    profile.client.appName = QStringLiteral("Desktop");
    return profile;
}

void waitUntilIdle(MainWindow& window) {
    if (!QTest::qWaitFor([&window] { return !window.isRunning(); }, 15000)) qWarning("the run did not end");
}

class Studio {
public:
    Studio(const QDir& folder, const QString& filter) : folder_(folder), filter_(filter) {}

    void shoot(const QString& name, const Scene& scene) {
        if (!name.contains(filter_)) return;
        for (const Qt::ColorScheme scheme : {Qt::ColorScheme::Light, Qt::ColorScheme::Dark}) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
            QGuiApplication::styleHints()->setColorScheme(scheme);
#endif
            const QString file = QStringLiteral("%1-%2.png").arg(name, scheme == Qt::ColorScheme::Dark ? QStringLiteral("dark") : QStringLiteral("light"));
            draw(folder_.filePath(file), scene);
        }
    }

private:
    void draw(const QString& path, const Scene& scene) {
        QSettings().clear();
        QTemporaryDir dir;
        const ProfileStore store(dir.filePath(QStringLiteral("profiles.json")));
        if (scene.store.isEmpty()) {
            if (!scene.computers.empty()) store.save(scene.computers, nullptr);
        } else {
            QFile file(store.path());
            if (file.open(QIODevice::WriteOnly)) file.write(scene.store.toUtf8());
        }
        const TimingHistory history(TimingHistory::pathBeside(store.path()));
        for (const Profile& profile : scene.computers) {
            if (scene.learnedMs > 0) history.record(profile.name, scene.learnedMs);
        }
        scene.script->probesCreated = 0;
        scene.script->readersAsked = 0;
        QSettings().setValue(QLatin1String(MainWindow::kShowDetailsKey), scene.details);
        MainWindow window(store, factoriesOf(scene.script));
        window.setNotifier(nullptr);
        window.setDockProgress(nullptr);
        window.setQuitHook([] {});
        window.menuBar()->hide();  // in the app it is at the top of the screen
        window.setAttribute(Qt::WA_DontShowOnScreen);
        window.resize(scene.size);
        if (!scene.onLaunch.isEmpty()) window.setConnectOnLaunch(scene.onLaunch);
        window.show();
        if (scene.act) scene.act(window);
        QTest::qWait(80);
        const bool saved = window.grab().save(path);
        std::printf("%s %s\n", saved ? "drew" : "COULD NOT DRAW", qPrintable(path));
    }

    QDir folder_;
    QString filter_;
};

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: wakedeck_window_shots <folder> [part of a name]\n");
        return 2;
    }
    qputenv("QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM", "1");
    qputenv("WAKEDECK_TAILSCALE_CLI", "/nonexistent/wakedeck-test-tailscale");
    qputenv("WAKEDECK_MOONLIGHT_PLIST", "/nonexistent/wakedeck-test-moonlight.plist");
    QTemporaryDir settings;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("WakeDeckTests"));
    QCoreApplication::setApplicationName(QStringLiteral("window_shots"));
    const QDir folder(QString::fromLocal8Bit(argv[1]));
    if (!folder.mkpath(QStringLiteral("."))) return 1;
    Studio studio(folder, argc > 2 ? QString::fromLocal8Bit(argv[2]) : QString());

    const QString living = QStringLiteral("Living Room PC");
    const std::vector<Profile> three{gamingPc(living), gamingPc(QStringLiteral("Office PC")), gamingPc(QStringLiteral("Den PC"))};
    const auto asleep = [] {
        auto script = std::make_shared<Script>();
        script->statuses = {ProbeStatus::TimedOut};
        script->tailscaleState = QStringLiteral("Running");
        return script;
    };

    Scene empty;
    studio.shoot(QStringLiteral("01-empty"), empty);

    Scene refused;
    refused.store = QStringLiteral("{\"schemaVersion\": 99, \"profiles\": []}");
    studio.shoot(QStringLiteral("02-refused"), refused);

    Scene idle;
    idle.computers = three;
    idle.computers[0].notes = QStringLiteral("Under the TV. The power strip must be on.");
    idle.onLaunch = living;
    studio.shoot(QStringLiteral("03-idle"), idle);

    Scene countdown = idle;
    countdown.act = [](MainWindow& window) { window.beginConnectOnLaunch(); };
    studio.shoot(QStringLiteral("04-countdown"), countdown);

    Scene waiting;
    waiting.computers = three;
    waiting.script = asleep();
    waiting.learnedMs = 34000;
    waiting.act = [](MainWindow& window) {
        window.startWakeAndConnect();
        QTest::qWait(6300);
    };
    studio.shoot(QStringLiteral("05-waiting"), waiting);

    Scene ready;
    ready.computers = three;
    ready.script = asleep();
    ready.script->statuses = std::vector<ProbeStatus>(5, ProbeStatus::TimedOut);
    ready.script->statuses.push_back(ProbeStatus::Ready);
    ready.act = [](MainWindow& window) {
        window.startWakeAndConnect();
        waitUntilIdle(window);
    };
    studio.shoot(QStringLiteral("06-ready"), ready);

    Scene readyAtOnce = ready;
    readyAtOnce.script = std::make_shared<Script>();
    readyAtOnce.script->tailscaleState = QStringLiteral("Running");
    studio.shoot(QStringLiteral("07-ready-at-once"), readyAtOnce);

    Scene failure = ready;
    failure.script = asleep();
    for (Profile& profile : failure.computers) profile.overallTimeoutMs = 2500;
    studio.shoot(QStringLiteral("08-failure"), failure);
    failure.size = QSize(720, 480);
    studio.shoot(QStringLiteral("09-failure-small"), failure);

    Scene noClient = ready;
    noClient.script = std::make_shared<Script>();
    noClient.script->launchOk = false;
    studio.shoot(QStringLiteral("10-client-not-opened"), noClient);

    Scene longName = waiting;
    longName.computers.insert(longName.computers.begin(),
                              gamingPc(QStringLiteral("The very long name of the gaming computer in the living room next to the window")));
    longName.size = QSize(720, 480);
    longName.act = [](MainWindow& window) {
        window.startWakeAndConnect();
        QTest::qWait(1500);
    };
    studio.shoot(QStringLiteral("11-long-name-small"), longName);

    Scene details = ready;
    details.details = true;
    details.size = QSize(880, 760);
    studio.shoot(QStringLiteral("12-details"), details);

    Scene question = waiting;
    question.act = [](MainWindow& window) {
        window.questionPanel()->ask({QStringLiteral("appOpen"), QStringLiteral("Cyberpunk is already open on this PC"),
                                     QStringLiteral("You can go on where you left off, or open Desktop instead."),
                                     {{QStringLiteral("resume"), QStringLiteral("Resume Cyberpunk"), {}},
                                      {QStringLiteral("open"), QStringLiteral("Open Desktop instead"), {}},
                                      {QStringLiteral("cancel"), QStringLiteral("Cancel"), {}}},
                                     QStringLiteral("resume"), QStringLiteral("cancel"), app::Glyph::Choice,
                                     QStringLiteral("Ready, waiting for your choice")});
    };
    studio.shoot(QStringLiteral("13-question"), question);

    Scene afterPlay = readyAtOnce;
    afterPlay.act = [](MainWindow& window) {
        window.startWakeAndConnect();
        waitUntilIdle(window);
        app::Question state;
        state.id = QStringLiteral("afterPlay");
        state.title = QStringLiteral("Moonlight closed. Checking that the PC goes to sleep… 0:15");
        state.buttons = {{QStringLiteral("quit"), QStringLiteral("Quit now"), {}}};
        state.glyph = app::Glyph::Busy;
        state.stateText = QStringLiteral("Moonlight closed");
        state.stateGlyph = app::Glyph::Busy;
        window.questionPanel()->ask(state);
    };
    studio.shoot(QStringLiteral("14-after-play"), afterPlay);

    Scene choices = idle;
    choices.act = [](MainWindow& window) {
        window.runHeader()->setConnectChoices({{QStringLiteral("a"), QStringLiteral("Steam Big Picture"), {}}});
        window.runHeader()->setQualities({QStringLiteral("Home"), QStringLiteral("Away")}, QStringLiteral("Away"));
    };
    studio.shoot(QStringLiteral("15-choices"), choices);

    Scene checked = idle;
    checked.script->statuses = {ProbeStatus::Ready, ProbeStatus::TimedOut, ProbeStatus::Ready};
    checked.act = [](MainWindow& window) {
        window.startCheckAll();
        waitUntilIdle(window);
    };
    studio.shoot(QStringLiteral("16-checked-all"), checked);

    Scene large = failure;
    large.size = QSize(1800, 1100);
    large.details = true;
    studio.shoot(QStringLiteral("17-very-large"), large);
    return 0;
}
