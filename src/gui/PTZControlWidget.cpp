#include "PTZControlWidget.h"
#include "CameraSettingsWidget.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QStackedWidget>

class PresetButton : public QStackedWidget
{
    Q_OBJECT

public:
    PresetButton(int index, QWidget *parent)
        : QStackedWidget(parent), m_index(index)
    {
        m_button = new QPushButton(this);
        m_button->setProperty("presetIndex", index);
        m_button->setContextMenuPolicy(Qt::CustomContextMenu);
        addWidget(m_button);
        m_editor = new QLineEdit(this);
        m_editor->setAlignment(Qt::AlignCenter);
        m_editor->setMaxLength(32);
        addWidget(m_editor);

        connect(m_button, &QPushButton::clicked, this, [this]() {
            if (m_defined) emit recallRequested();
            else emit saveRequested();
        });
        connect(m_button, &QPushButton::customContextMenuRequested, this, &PresetButton::showMenu);
        connect(m_editor, &QLineEdit::editingFinished, this, [this]() {
            if (currentWidget() != m_editor) return;
            QString name = m_editor->text().trimmed();
            name.replace('\n', ' ');
            name.replace('\r', ' ');
            setCurrentWidget(m_button);
            if (!name.isEmpty() && name != m_name) emit renameRequested(name);
        });
    }

    void setPreset(bool defined, const QString &name)
    {
        const QSignalBlocker blocker(m_editor);
        setCurrentWidget(m_button);
        m_defined = defined;
        m_name = name.trimmed().isEmpty() ? QString::number(m_index + 1) : name;
        m_button->setText(defined ? m_name : tr("Empty %1").arg(m_index + 1));
        m_button->setToolTip(defined
            ? tr("Click to recall. Right-click to update, rename or clear.")
            : tr("Empty preset. Click to save."));
    }

signals:
    void saveRequested();
    void recallRequested();
    void clearRequested();
    void renameRequested(const QString &name);

private:
    void showMenu(const QPoint &position)
    {
        QMenu menu(this);
        QAction *save = menu.addAction(m_defined ? tr("Update") : tr("Set"));
        QAction *clear = m_defined ? menu.addAction(tr("Clear")) : nullptr;
        QAction *rename = m_defined ? menu.addAction(tr("Rename")) : nullptr;
        QAction *selected = menu.exec(m_button->mapToGlobal(position));
        if (!selected) return;
        if (selected == save) emit saveRequested();
        else if (selected == clear) emit clearRequested();
        else if (selected == rename) {
            m_editor->setText(m_name);
            setCurrentWidget(m_editor);
            m_editor->setFocus();
            m_editor->selectAll();
        }
    }

    int m_index;
    bool m_defined = false;
    QString m_name;
    QPushButton *m_button;
    QLineEdit *m_editor;
};

PTZControlWidget::PTZControlWidget(CameraController *controller, QWidget *parent)
    : QWidget(parent)
    , m_controller(controller)
    , m_settingsWidget(nullptr)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 14);
    layout->setSpacing(14);

    auto makeGroup = [this, layout](auto &buttons) {
        auto *group = new QGroupBox(tr("Presets"), this);
        auto *row = new QHBoxLayout(group);
        row->setContentsMargins(16, 16, 16, 16);
        row->setSpacing(8);
        for (int i = 0; i < 3; ++i) {
            buttons[i] = new PresetButton(i, group);
            row->addWidget(buttons[i], 1);
        }
        layout->addWidget(group);
        return group;
    };
    m_positionPresetGroup = makeGroup(m_positionButtons);
    m_imagePresetGroup = makeGroup(m_imageButtons);
    layout->addStretch();

    for (int i = 0; i < 3; ++i) {
        auto *position = m_positionButtons[i];
        connect(position, &PresetButton::saveRequested, this, [this, i]() { storePreset(i); });
        connect(position, &PresetButton::recallRequested, this, [this, i]() { recallPreset(i); });
        connect(position, &PresetButton::clearRequested, this, [this, i]() { clearPreset(i); });
        connect(position, &PresetButton::renameRequested, this, [this, i](const QString &name) {
            auto &preset = m_presets[i];
            if (m_controller->hasTiny4kCapabilities() && !m_controller->renameHardwarePreset(i, name))
                return;
            preset.name = name;
            updatePresetLabel(i);
            emit presetUpdated(i, preset.pan, preset.tilt, preset.zoom, true, name);
        });

        auto *image = m_imageButtons[i];
        connect(image, &PresetButton::saveRequested, this, [this, i]() { storeImagePreset(i); });
        connect(image, &PresetButton::recallRequested, this, [this, i]() {
            m_controller->recallImagePreset(m_imagePresets[i]);
        });
        connect(image, &PresetButton::clearRequested, this, [this, i]() { clearImagePreset(i); });
        connect(image, &PresetButton::renameRequested, this, [this, i](const QString &name) {
            m_imagePresets[i].name = name.toStdString();
            updateImagePresetLabel(i);
            emit imagePresetUpdated(i);
        });
    }
    applyPresetStates({});
    applyImagePresetStates({});
}

void PTZControlWidget::applyPresetStates(const std::array<PresetState, 3> &presets)
{
    m_presets = presets;
    for (int i = 0; i < 3; ++i) {
        if (m_presets[i].name.trimmed().isEmpty())
            m_presets[i].name = QString::number(i + 1);
        updatePresetLabel(i);
    }
}

std::array<PTZControlWidget::PresetState, 3> PTZControlWidget::currentPresets() const
{
    return m_presets;
}

void PTZControlWidget::recallPreset(int index)
{
    if (index < 0 || index >= static_cast<int>(m_presets.size())) return;
    const auto &preset = m_presets[index];
    // A global shortcut must never overwrite or create a preset.
    if (preset.defined)
        m_controller->recallPositionPreset(index, preset.pan, preset.tilt, preset.zoom);
}

void PTZControlWidget::storePreset(int index)
{
    if (index < 0 || index >= static_cast<int>(m_presets.size())) {
        return;
    }

    auto state = m_controller->getCurrentState();
    if (m_controller->hasTiny4kCapabilities()
            && !m_controller->saveHardwarePreset(index, state, m_presets[index].name)) {
        return;
    }
    auto &preset = m_presets[static_cast<size_t>(index)];
    preset.defined = true;
    preset.pan = state.pan;
    preset.tilt = state.tilt;
    preset.zoom = state.zoom;
    updatePresetLabel(index);

    emit presetUpdated(index, preset.pan, preset.tilt, preset.zoom,
                       true, preset.name);
}

void PTZControlWidget::clearPreset(int index)
{
    if (index < 0 || index >= static_cast<int>(m_presets.size())) {
        return;
    }
    auto &preset = m_presets[static_cast<size_t>(index)];
    if (preset.defined && m_controller->hasTiny4kCapabilities()
            && !m_controller->deleteHardwarePreset(index)) return;
    preset.defined = false;
    preset.name = QString::number(index + 1);
    updatePresetLabel(index);
    emit presetUpdated(index, preset.pan, preset.tilt, preset.zoom,
                       false, preset.name);
}

void PTZControlWidget::updatePresetLabel(int index)
{
    const auto &preset = m_presets[index];
    m_positionButtons[index]->setPreset(preset.defined, preset.name);
}

void PTZControlWidget::storeImagePreset(int index)
{
    if (!m_settingsWidget) {
        return;
    }
    if (index < 0 || index >= static_cast<int>(m_imagePresets.size())) {
        return;
    }

    auto &preset = m_imagePresets[static_cast<size_t>(index)];
    preset.defined = true;
    preset.hdrEnabled = m_settingsWidget->isHDREnabled();
    preset.fovMode = m_settingsWidget->getFOVMode();
    preset.faceAE = m_settingsWidget->isFaceAEEnabled();
    preset.faceFocus = m_controller->getCurrentState().faceFocusEnabled;
    preset.brightness = m_settingsWidget->getBrightness();
    preset.contrast = m_settingsWidget->getContrast();
    preset.saturation = m_settingsWidget->getSaturation();
    preset.whiteBalance = m_settingsWidget->getWhiteBalance();
    preset.whiteBalanceKelvin = m_settingsWidget->getWhiteBalanceKelvin();
    updateImagePresetLabel(index);

    emit imagePresetUpdated(index);
}

void PTZControlWidget::clearImagePreset(int index)
{
    m_imagePresets[index] = {};
    updateImagePresetLabel(index);
    emit imagePresetUpdated(index);
}

void PTZControlWidget::updateImagePresetLabel(int index)
{
    const auto &preset = m_imagePresets[index];
    m_imageButtons[index]->setPreset(preset.defined, QString::fromStdString(preset.name));
}

void PTZControlWidget::applyImagePresetStates(const std::array<ImagePresetState, 3> &presets)
{
    m_imagePresets = presets;
    for (int i = 0; i < 3; ++i)
        updateImagePresetLabel(i);
}

std::array<PTZControlWidget::ImagePresetState, 3> PTZControlWidget::currentImagePresets() const
{
    return m_imagePresets;
}

#include "PTZControlWidget.moc"
