#pragma once

class QMenu;
class QWidget;

namespace wakedeck {
struct Profile;
namespace app {
class RunController;
class UpdateService;

void showReadiness(QWidget* parent, RunController& runs, Profile profile);
void showRecentRuns(QWidget* parent, RunController& runs);
void addUpdateActions(QWidget* parent, QMenu* menu, UpdateService* updates);
}  // namespace app
}  // namespace wakedeck
