// QualitiesEditor: the list of picture qualities of one computer and which one
// is used, with a small dialog to change one of them.
#pragma once

#include <QDialog>
#include <QString>
#include <QWidget>
#include <vector>

#include "engine/Profile.h"

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;

namespace wakedeck::app {

// "1920 x 1080, 60 frames per second, 20 Mbps, HDR off"
QString qualityText(const StreamQuality& quality);

// The two to start from: "Home" leaves everything to Moonlight, "Away" is
// lighter, for a slower connection.
std::vector<StreamQuality> presetQualities();

class QualityDialog final : public QDialog {
    Q_OBJECT
public:
    // `others`: the qualities already in the list, so that two never share a name.
    QualityDialog(const StreamQuality& quality, std::vector<StreamQuality> others, QWidget* parent = nullptr);
    StreamQuality quality() const;  // what the fields say now
    QString problem() const;        // empty when that can be saved

private:
    void buildFields();
    void showSize();
    void onAccept();

    StreamQuality given_;
    std::vector<StreamQuality> others_;
    QLineEdit* nameEdit_ = nullptr;
    QComboBox* sizeCombo_ = nullptr;
    QWidget* otherSize_ = nullptr;
    QSpinBox* widthSpin_ = nullptr;
    QSpinBox* heightSpin_ = nullptr;
    QSpinBox* fpsSpin_ = nullptr;
    QDoubleSpinBox* bitrateSpin_ = nullptr;
    QComboBox* hdrCombo_ = nullptr;
    QComboBox* codecCombo_ = nullptr;
    QLabel* problemLabel_ = nullptr;
};

class QualitiesEditor final : public QWidget {
    Q_OBJECT
public:
    explicit QualitiesEditor(QWidget* parent = nullptr);

    void setQualities(std::vector<StreamQuality> qualities, const QString& selected);
    const std::vector<StreamQuality>& qualities() const { return qualities_; }
    QString selected() const;  // the name of the one in use; empty: Moonlight's own settings

    void addPresets();  // those of presetQualities() whose names are still free
    void add(const StreamQuality& quality);
    void replace(int row, const StreamQuality& quality);  // the one in use stays in use under its new name
    void remove(int row);

private:
    void addNew();
    void editCurrent();
    void refresh(const QString& selected);
    void updateButtons();

    std::vector<StreamQuality> qualities_;
    QComboBox* useCombo_ = nullptr;
    QListWidget* list_ = nullptr;
    QPushButton* presetsButton_ = nullptr;
    QPushButton* addButton_ = nullptr;
    QPushButton* editButton_ = nullptr;
    QPushButton* removeButton_ = nullptr;
};

}  // namespace wakedeck::app
