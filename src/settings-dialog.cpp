#include "multi-replay-settings.h"

#include <obs-frontend-api.h>

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QList>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QString>
#include <QVBoxLayout>
#include <QWidget>

static const char *MULTI_REPLAY_DOCK_ID = "com.ahzum.multi-replay-buffer.dock";

static QWidget *multiReplayDock = nullptr;
static QLabel *replayStatusLabel = nullptr;
static QLabel *slotStatusLabel = nullptr;
static QPushButton *toggleReplayButton = nullptr;
static QPushButton *saveAllButton = nullptr;
static QList<QCheckBox *> dockEnabledChecks;
static QList<QSpinBox *> dockSecondsSpins;
static QList<QPushButton *> dockSaveButtons;

void multi_replay_open_settings_dialog(void)
{
	QWidget *parent = static_cast<QWidget *>(obs_frontend_get_main_window());
	QDialog dialog(parent);
	dialog.setWindowTitle(QStringLiteral("Multi Replay Buffer Settings"));
	dialog.setModal(true);

	QVBoxLayout *layout = new QVBoxLayout(&dialog);
	QGroupBox *slotsGroup = new QGroupBox(QStringLiteral("Replay Slots"), &dialog);
	QGridLayout *slotsLayout = new QGridLayout(slotsGroup);

	slotsLayout->addWidget(new QLabel(QStringLiteral("Slot"), slotsGroup), 0, 0);
	slotsLayout->addWidget(new QLabel(QStringLiteral("Enabled"), slotsGroup), 0, 1);
	slotsLayout->addWidget(new QLabel(QStringLiteral("Length"), slotsGroup), 0, 2);

	const size_t slotCount = multi_replay_get_slot_count();
	QList<QCheckBox *> enabledChecks;
	QList<QSpinBox *> secondsSpins;
	enabledChecks.reserve(static_cast<qsizetype>(slotCount));
	secondsSpins.reserve(static_cast<qsizetype>(slotCount));

	for (size_t i = 0; i < slotCount; i++) {
		QLabel *nameLabel = new QLabel(QString::fromUtf8(multi_replay_get_slot_name(i)), slotsGroup);
		QCheckBox *enabledCheck = new QCheckBox(slotsGroup);
		QSpinBox *secondsSpin = new QSpinBox(slotsGroup);

		enabledCheck->setChecked(multi_replay_get_slot_enabled(i));
		secondsSpin->setRange(5, 1800);
		secondsSpin->setSingleStep(5);
		secondsSpin->setSuffix(QStringLiteral(" seconds"));
		secondsSpin->setValue(multi_replay_get_slot_seconds(i));

		slotsLayout->addWidget(nameLabel, static_cast<int>(i + 1), 0);
		slotsLayout->addWidget(enabledCheck, static_cast<int>(i + 1), 1);
		slotsLayout->addWidget(secondsSpin, static_cast<int>(i + 1), 2);

		enabledChecks.append(enabledCheck);
		secondsSpins.append(secondsSpin);
	}

	layout->addWidget(slotsGroup);

	QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
	layout->addWidget(buttons);

	if (dialog.exec() != QDialog::Accepted)
		return;

	for (size_t i = 0; i < slotCount; i++) {
		multi_replay_set_slot_settings(i, enabledChecks[static_cast<qsizetype>(i)]->isChecked(),
					       secondsSpins[static_cast<qsizetype>(i)]->value());
	}
}

static QWidget *find_dock_container(QWidget *widget)
{
	QWidget *current = widget;

	while (current) {
		if (qobject_cast<QDockWidget *>(current))
			return current;

		current = current->parentWidget();
	}

	return widget;
}

static QWidget *create_multi_replay_dock_widget(void)
{
	QWidget *dock = new QWidget();
	dock->setObjectName(QStringLiteral("multiReplayBufferDock"));
	dock->setAccessibleName(QStringLiteral("Multi Replay Buffer"));
	dock->setMinimumWidth(280);

	QVBoxLayout *layout = new QVBoxLayout(dock);
	layout->setContentsMargins(8, 8, 8, 8);
	layout->setSpacing(8);

	QGroupBox *statusGroup = new QGroupBox(QStringLiteral("Replay Buffer"), dock);
	QVBoxLayout *statusLayout = new QVBoxLayout(statusGroup);
	replayStatusLabel = new QLabel(statusGroup);
	slotStatusLabel = new QLabel(statusGroup);
	toggleReplayButton = new QPushButton(statusGroup);

	statusLayout->addWidget(replayStatusLabel);
	statusLayout->addWidget(slotStatusLabel);
	statusLayout->addWidget(toggleReplayButton);
	layout->addWidget(statusGroup);

	QGroupBox *slotsGroup = new QGroupBox(QStringLiteral("Replay Slots"), dock);
	QGridLayout *slotsLayout = new QGridLayout(slotsGroup);
	slotsLayout->setColumnStretch(0, 1);

	slotsLayout->addWidget(new QLabel(QStringLiteral("Slot"), slotsGroup), 0, 0);
	slotsLayout->addWidget(new QLabel(QStringLiteral("On"), slotsGroup), 0, 1);
	slotsLayout->addWidget(new QLabel(QStringLiteral("Length"), slotsGroup), 0, 2);
	slotsLayout->addWidget(new QLabel(QStringLiteral("Save"), slotsGroup), 0, 3);

	dockEnabledChecks.clear();
	dockSecondsSpins.clear();
	dockSaveButtons.clear();

	const size_t slotCount = multi_replay_get_slot_count();
	for (size_t i = 0; i < slotCount; i++) {
		QLabel *nameLabel = new QLabel(QString::fromUtf8(multi_replay_get_slot_name(i)), slotsGroup);
		QCheckBox *enabledCheck = new QCheckBox(slotsGroup);
		QSpinBox *secondsSpin = new QSpinBox(slotsGroup);
		QPushButton *saveButton = new QPushButton(QStringLiteral("Save"), slotsGroup);

		secondsSpin->setRange(5, 1800);
		secondsSpin->setSingleStep(5);
		secondsSpin->setSuffix(QStringLiteral(" s"));

		const size_t slotIndex = i;
		QObject::connect(enabledCheck, &QCheckBox::toggled, [slotIndex, enabledCheck, secondsSpin](bool checked) {
			multi_replay_set_slot_settings(slotIndex, checked, secondsSpin->value());
			multi_replay_refresh_dock();
		});
		QObject::connect(secondsSpin, qOverload<int>(&QSpinBox::valueChanged),
				 [slotIndex, enabledCheck](int seconds) {
					 multi_replay_set_slot_settings(slotIndex, enabledCheck->isChecked(), seconds);
					 multi_replay_refresh_dock();
				 });
		QObject::connect(saveButton, &QPushButton::clicked,
				 [slotIndex]() { multi_replay_save_slot(slotIndex); });

		slotsLayout->addWidget(nameLabel, static_cast<int>(i + 1), 0);
		slotsLayout->addWidget(enabledCheck, static_cast<int>(i + 1), 1);
		slotsLayout->addWidget(secondsSpin, static_cast<int>(i + 1), 2);
		slotsLayout->addWidget(saveButton, static_cast<int>(i + 1), 3);

		dockEnabledChecks.append(enabledCheck);
		dockSecondsSpins.append(secondsSpin);
		dockSaveButtons.append(saveButton);
	}

	layout->addWidget(slotsGroup);

	saveAllButton = new QPushButton(QStringLiteral("Save All"), dock);
	layout->addWidget(saveAllButton);
	layout->addStretch();

	QObject::connect(toggleReplayButton, &QPushButton::clicked, []() {
		multi_replay_toggle_obs_replay_buffer();
		multi_replay_refresh_dock();
	});
	QObject::connect(saveAllButton, &QPushButton::clicked, []() { multi_replay_save_all(); });

	return dock;
}

void multi_replay_refresh_dock(void)
{
	if (!multiReplayDock)
		return;

	const bool obsReplayActive = multi_replay_obs_replay_buffer_active();
	const bool multiReplayActive = multi_replay_output_is_active();
	bool anyEnabled = false;

	if (replayStatusLabel) {
		replayStatusLabel->setText(obsReplayActive ? QStringLiteral("OBS Replay Buffer: running")
							   : QStringLiteral("OBS Replay Buffer: stopped"));
	}

	if (slotStatusLabel) {
		slotStatusLabel->setText(multiReplayActive ? QStringLiteral("Multi Replay Buffer: active")
							   : QStringLiteral("Multi Replay Buffer: waiting"));
	}

	if (toggleReplayButton)
		toggleReplayButton->setText(obsReplayActive ? QStringLiteral("Stop Replay Buffer")
							   : QStringLiteral("Start Replay Buffer"));

	const qsizetype slotCount = static_cast<qsizetype>(multi_replay_get_slot_count());
	for (qsizetype i = 0; i < slotCount; i++) {
		const bool enabled = multi_replay_get_slot_enabled(static_cast<size_t>(i));
		const int seconds = multi_replay_get_slot_seconds(static_cast<size_t>(i));

		anyEnabled = anyEnabled || enabled;

		if (i < dockEnabledChecks.size() && dockEnabledChecks[i]) {
			QSignalBlocker blocker(dockEnabledChecks[i]);
			dockEnabledChecks[i]->setChecked(enabled);
		}

		if (i < dockSecondsSpins.size() && dockSecondsSpins[i]) {
			QSignalBlocker blocker(dockSecondsSpins[i]);
			dockSecondsSpins[i]->setValue(seconds);
		}

		if (i < dockSaveButtons.size() && dockSaveButtons[i])
			dockSaveButtons[i]->setEnabled(obsReplayActive && enabled);
	}

	if (saveAllButton)
		saveAllButton->setEnabled(obsReplayActive && anyEnabled);
}

void multi_replay_register_dock(void)
{
	if (multiReplayDock)
		return;

	QWidget *dock = create_multi_replay_dock_widget();
	if (!obs_frontend_add_dock_by_id(MULTI_REPLAY_DOCK_ID, "Multi Replay Buffer", dock)) {
		delete dock;
		return;
	}

	multiReplayDock = dock;
	QWidget *container = find_dock_container(multiReplayDock);
	container->show();
	multiReplayDock->show();
	multi_replay_refresh_dock();
}

void multi_replay_show_dock(void)
{
	if (!multiReplayDock)
		multi_replay_register_dock();

	if (!multiReplayDock)
		return;

	QWidget *container = find_dock_container(multiReplayDock);
	container->show();
	container->raise();
	container->activateWindow();
	multiReplayDock->show();
	multi_replay_refresh_dock();
}

void multi_replay_unregister_dock(void)
{
	if (!multiReplayDock)
		return;

	obs_frontend_remove_dock(MULTI_REPLAY_DOCK_ID);
	multiReplayDock = nullptr;
	replayStatusLabel = nullptr;
	slotStatusLabel = nullptr;
	toggleReplayButton = nullptr;
	saveAllButton = nullptr;
	dockEnabledChecks.clear();
	dockSecondsSpins.clear();
	dockSaveButtons.clear();
}
