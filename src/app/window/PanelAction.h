// PanelAction: one button of a panel or one entry of a menu that the caller
// decides about. `text` is shown; `id` comes back in the panel's signal.
#pragma once

#include <QString>
#include <vector>

namespace wakedeck::app {

struct PanelAction {
    QString id;
    QString text;
    QString toolTip;
    bool prominent = false;  // the one thing that most likely helps
    bool operator==(const PanelAction& o) const {
        return id == o.id && text == o.text && toolTip == o.toolTip && prominent == o.prominent;
    }
};

// Buttons and menus read "&" as a shortcut mark; a name may simply contain one.
inline QString escapedForButton(QString text) {
    return text.replace(QLatin1Char('&'), QLatin1String("&&"));
}

}  // namespace wakedeck::app
