#include "QualitiesEditor.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSize>
#include <QSpinBox>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <utility>

namespace wakedeck::app {
namespace {

// The bit rate is saved in kbps and shown in Mbps with one decimal.
double shownMbps(int kbps) {
    return std::round(kbps / 100.0) / 10.0;
}

bool sameName(const QString& a, const QString& b) {
    return a.trimmed().compare(b.trimmed(), Qt::CaseInsensitive) == 0;
}

bool contains(const std::vector<StreamQuality>& qualities, const QString& name) {
    return std::any_of(qualities.begin(), qualities.end(), [&name](const StreamQuality& q) { return sameName(q.name, name); });
}

void selectData(QComboBox* combo, const QString& value) {
    combo->setCurrentIndex(std::max(0, combo->findData(value)));
}

}  // namespace

QString qualityText(const StreamQuality& quality) {
    QStringList parts;
    if (quality.width != 0) parts << QStringLiteral("%1 x %2").arg(quality.width).arg(quality.height);
    if (quality.fps != 0) parts << QStringLiteral("%1 frames per second").arg(quality.fps);
    if (quality.bitrateKbps != 0) parts << QStringLiteral("%1 Mbps").arg(quality.bitrateKbps / 1000.0);
    if (quality.hdr != QLatin1String("default")) parts << QStringLiteral("HDR %1").arg(quality.hdr);
    if (quality.codec == QLatin1String("auto")) {
        parts << QStringLiteral("automatic video format");
    } else if (quality.codec != QLatin1String("default")) {
        parts << quality.codec;
    }
    return parts.isEmpty() ? QStringLiteral("Moonlight's own settings") : parts.join(QStringLiteral(", "));
}

std::vector<StreamQuality> presetQualities() {
    StreamQuality home;
    home.name = QStringLiteral("Home");
    StreamQuality away;
    away.name = QStringLiteral("Away");
    away.width = 1920;
    away.height = 1080;
    away.fps = 60;
    away.bitrateKbps = 20000;
    away.hdr = QStringLiteral("off");
    return {home, away};
}

// ---- One quality -------------------------------------------------------------

QualityDialog::QualityDialog(const StreamQuality& quality, std::vector<StreamQuality> others, QWidget* parent)
    : QDialog(parent), given_(quality), others_(std::move(others)) {
    setObjectName(QStringLiteral("qualityDialog"));
    setWindowTitle(quality.name.isEmpty() ? QStringLiteral("Add a quality") : QStringLiteral("Edit quality"));
    buildFields();
    nameEdit_->setText(quality.name);
    const int size = sizeCombo_->findData(QSize(quality.width, quality.height));
    sizeCombo_->setCurrentIndex(size >= 0 ? size : sizeCombo_->count() - 1);
    if (quality.width != 0) {
        widthSpin_->setValue(quality.width);
        heightSpin_->setValue(quality.height);
    }
    fpsSpin_->setValue(quality.fps);
    bitrateSpin_->setValue(shownMbps(quality.bitrateKbps));
    selectData(hdrCombo_, quality.hdr);
    selectData(codecCombo_, quality.codec);
    showSize();
}

void QualityDialog::buildFields() {
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    const QString moonlights = QStringLiteral("Moonlight's setting");

    nameEdit_ = new QLineEdit(this);
    nameEdit_->setObjectName(QStringLiteral("qualityNameEdit"));
    nameEdit_->setPlaceholderText(QStringLiteral("for example Hotel"));
    form->addRow(QStringLiteral("Name:"), nameEdit_);

    sizeCombo_ = new QComboBox(this);
    sizeCombo_->setObjectName(QStringLiteral("qualitySizeCombo"));
    sizeCombo_->addItem(moonlights, QSize(0, 0));
    for (const QSize& size : {QSize(1280, 720), QSize(1920, 1080), QSize(2560, 1440), QSize(3840, 2160)}) {
        sizeCombo_->addItem(QStringLiteral("%1 x %2").arg(size.width()).arg(size.height()), size);
    }
    sizeCombo_->addItem(QStringLiteral("Another size"), QSize());
    form->addRow(QStringLiteral("Picture size:"), sizeCombo_);
    otherSize_ = new QWidget(this);
    auto* sizeRow = new QHBoxLayout(otherSize_);
    sizeRow->setContentsMargins(0, 0, 0, 0);
    widthSpin_ = new QSpinBox(otherSize_);
    widthSpin_->setObjectName(QStringLiteral("qualityWidthSpin"));
    widthSpin_->setAccessibleName(QStringLiteral("Width"));
    widthSpin_->setRange(640, 7680);
    widthSpin_->setValue(1920);
    heightSpin_ = new QSpinBox(otherSize_);
    heightSpin_->setObjectName(QStringLiteral("qualityHeightSpin"));
    heightSpin_->setAccessibleName(QStringLiteral("Height"));
    heightSpin_->setRange(360, 4320);
    heightSpin_->setValue(1200);
    sizeRow->addWidget(widthSpin_);
    sizeRow->addWidget(new QLabel(QStringLiteral("x"), otherSize_));
    sizeRow->addWidget(heightSpin_);
    sizeRow->addStretch();
    form->addRow(QStringLiteral("Width x height:"), otherSize_);

    fpsSpin_ = new QSpinBox(this);
    fpsSpin_->setObjectName(QStringLiteral("qualityFpsSpin"));
    fpsSpin_->setRange(0, 480);
    fpsSpin_->setSpecialValueText(moonlights);
    form->addRow(QStringLiteral("Frames per second:"), fpsSpin_);

    bitrateSpin_ = new QDoubleSpinBox(this);
    bitrateSpin_->setObjectName(QStringLiteral("qualityBitrateSpin"));
    bitrateSpin_->setRange(0, 500);
    bitrateSpin_->setDecimals(1);
    bitrateSpin_->setSuffix(QStringLiteral(" Mbps"));
    bitrateSpin_->setSpecialValueText(QStringLiteral("Automatic"));
    form->addRow(QStringLiteral("Data rate:"), bitrateSpin_);

    hdrCombo_ = new QComboBox(this);
    hdrCombo_->setObjectName(QStringLiteral("qualityHdrCombo"));
    hdrCombo_->addItem(moonlights, QStringLiteral("default"));
    hdrCombo_->addItem(QStringLiteral("On"), QStringLiteral("on"));
    hdrCombo_->addItem(QStringLiteral("Off"), QStringLiteral("off"));
    form->addRow(QStringLiteral("HDR:"), hdrCombo_);

    codecCombo_ = new QComboBox(this);
    codecCombo_->setObjectName(QStringLiteral("qualityCodecCombo"));
    codecCombo_->addItem(moonlights, QStringLiteral("default"));
    codecCombo_->addItem(QStringLiteral("Automatic"), QStringLiteral("auto"));
    for (const char* codec : {"H.264", "HEVC", "AV1"}) codecCombo_->addItem(QLatin1String(codec), QLatin1String(codec));
    form->addRow(QStringLiteral("Video format:"), codecCombo_);
    layout->addLayout(form);

    auto* hint = new QLabel(QStringLiteral("The data rate is how much of your internet connection the picture may use. Away from "
                                           "home, choose less than the connection offers. Automatic uses a suggested rate if you set "
                                           "both resolution and frame rate. Otherwise Moonlight uses its settings."),
                            this);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    problemLabel_ = new QLabel(this);
    problemLabel_->setObjectName(QStringLiteral("qualityProblem"));
    problemLabel_->setWordWrap(true);
    problemLabel_->hide();
    layout->addWidget(problemLabel_);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    layout->addWidget(buttons);
    connect(sizeCombo_, &QComboBox::currentIndexChanged, this, [this](int) { showSize(); });
    connect(buttons, &QDialogButtonBox::accepted, this, &QualityDialog::onAccept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

void QualityDialog::showSize() {
    const bool another = !sizeCombo_->currentData().toSize().isValid();
    otherSize_->setEnabled(another);
    if (auto* form = qobject_cast<QFormLayout*>(layout()->itemAt(0)->layout())) form->setRowVisible(otherSize_, another);
}

StreamQuality QualityDialog::quality() const {
    StreamQuality quality;
    quality.name = nameEdit_->text().trimmed();
    const QSize size = sizeCombo_->currentData().toSize();
    quality.width = size.isValid() ? size.width() : widthSpin_->value();
    quality.height = size.isValid() ? size.height() : heightSpin_->value();
    quality.fps = fpsSpin_->value();
    // One decimal is shown; a rate nobody changed keeps its exact value.
    const double mbps = bitrateSpin_->value();
    const bool unchanged = std::abs(mbps - shownMbps(given_.bitrateKbps)) < 0.05;
    quality.bitrateKbps = unchanged ? given_.bitrateKbps : static_cast<int>(std::lround(mbps * 1000));
    quality.hdr = hdrCombo_->currentData().toString();
    quality.codec = codecCombo_->currentData().toString();
    return quality;
}

QString QualityDialog::problem() const {
    const StreamQuality now = quality();
    if (now.name.isEmpty()) return QStringLiteral("Give this quality a name.");
    if (contains(others_, now.name)) return QStringLiteral("Another quality is already called \"%1\".").arg(now.name);
    if (now.fps != 0 && now.fps < 10) return QStringLiteral("Choose at least 10 frames per second.");
    if (now.bitrateKbps != 0 && now.bitrateKbps < 500) return QStringLiteral("Choose a data rate of at least 0.5 Mbps.");
    return QString();
}

void QualityDialog::onAccept() {
    const QString text = problem();
    problemLabel_->setText(text);
    problemLabel_->setVisible(!text.isEmpty());
    if (text.isEmpty()) accept();
}

// ---- The list ----------------------------------------------------------------

QualitiesEditor::QualitiesEditor(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    useCombo_ = new QComboBox(this);
    useCombo_->setObjectName(QStringLiteral("qualityCombo"));
    useCombo_->setAccessibleName(QStringLiteral("Picture quality to use"));
    layout->addWidget(useCombo_);
    list_ = new QListWidget(this);
    list_->setObjectName(QStringLiteral("qualityList"));
    list_->setAccessibleName(QStringLiteral("Picture qualities"));
    list_->setWordWrap(true);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setFixedHeight(88);
    layout->addWidget(list_);

    auto* row = new QHBoxLayout;
    const auto addButton = [this, row](const QString& text, const char* name) {
        auto* button = new QPushButton(text, this);
        button->setObjectName(QLatin1String(name));
        button->setAutoDefault(false);
        row->addWidget(button);
        return button;
    };
    presetsButton_ = addButton(QStringLiteral("Add Home and Away"), "qualityPresetsButton");
    addButton_ = addButton(QStringLiteral("Add…"), "qualityAddButton");
    editButton_ = addButton(QStringLiteral("Edit…"), "qualityEditButton");
    removeButton_ = addButton(QStringLiteral("Remove"), "qualityRemoveButton");
    row->addStretch();
    layout->addLayout(row);

    connect(presetsButton_, &QPushButton::clicked, this, &QualitiesEditor::addPresets);
    connect(addButton_, &QPushButton::clicked, this, &QualitiesEditor::addNew);
    connect(editButton_, &QPushButton::clicked, this, &QualitiesEditor::editCurrent);
    connect(removeButton_, &QPushButton::clicked, this, [this] { remove(list_->currentRow()); });
    connect(list_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem*) { editCurrent(); });
    connect(list_, &QListWidget::currentRowChanged, this, [this](int) { updateButtons(); });
    refresh(QString());
}

void QualitiesEditor::setQualities(std::vector<StreamQuality> qualities, const QString& selected) {
    qualities_ = std::move(qualities);
    refresh(selected);
}

QString QualitiesEditor::selected() const {
    return useCombo_->currentData().toString();
}

void QualitiesEditor::addPresets() {
    for (const StreamQuality& preset : presetQualities()) {
        if (!contains(qualities_, preset.name)) add(preset);
    }
}

void QualitiesEditor::add(const StreamQuality& quality) {
    if (qualities_.size() >= static_cast<std::size_t>(ClientConfig::kMaxQualities)) return;
    const QString inUse = selected();
    qualities_.push_back(quality);
    refresh(inUse);
    list_->setCurrentRow(list_->count() - 1);
}

void QualitiesEditor::replace(int row, const StreamQuality& quality) {
    if (row < 0 || row >= static_cast<int>(qualities_.size())) return;
    StreamQuality& target = qualities_[static_cast<std::size_t>(row)];
    const QString inUse = sameName(selected(), target.name) ? quality.name : selected();
    target = quality;
    refresh(inUse);
    list_->setCurrentRow(row);
}

void QualitiesEditor::remove(int row) {
    if (row < 0 || row >= static_cast<int>(qualities_.size())) return;
    const QString inUse = selected();
    qualities_.erase(qualities_.begin() + row);
    refresh(inUse);
    list_->setCurrentRow(std::min(row, list_->count() - 1));
}

void QualitiesEditor::addNew() {
    QualityDialog dialog(StreamQuality{}, qualities_, this);
    if (dialog.exec() == QDialog::Accepted) add(dialog.quality());
}

void QualitiesEditor::editCurrent() {
    const int row = list_->currentRow();
    if (row < 0 || row >= static_cast<int>(qualities_.size())) return;
    std::vector<StreamQuality> others = qualities_;
    others.erase(others.begin() + row);
    QualityDialog dialog(qualities_[static_cast<std::size_t>(row)], std::move(others), this);
    if (dialog.exec() == QDialog::Accepted) replace(row, dialog.quality());
}

void QualitiesEditor::refresh(const QString& selected) {
    useCombo_->clear();
    list_->clear();
    useCombo_->addItem(QStringLiteral("Moonlight's own settings"), QString());
    for (const StreamQuality& quality : qualities_) {
        useCombo_->addItem(quality.name, quality.name);
        list_->addItem(QStringLiteral("%1: %2").arg(quality.name, qualityText(quality)));
    }
    int index = 0;
    for (int i = 1; i < useCombo_->count(); ++i) {
        if (sameName(useCombo_->itemData(i).toString(), selected)) index = i;
    }
    useCombo_->setCurrentIndex(index);
    list_->setVisible(!qualities_.empty());
    updateButtons();
}

void QualitiesEditor::updateButtons() {
    const auto presets = presetQualities();
    const std::size_t free = static_cast<std::size_t>(ClientConfig::kMaxQualities) - std::min<std::size_t>(qualities_.size(), ClientConfig::kMaxQualities);
    const bool missing = std::any_of(presets.begin(), presets.end(), [this](const StreamQuality& p) { return !contains(qualities_, p.name); });
    const bool chosen = list_->currentRow() >= 0;
    presetsButton_->setEnabled(free > 0 && missing);
    addButton_->setEnabled(free > 0);
    editButton_->setEnabled(chosen);
    removeButton_->setEnabled(chosen);
}

}  // namespace wakedeck::app
