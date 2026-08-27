#include "multi-replay-settings.h"

#include <obs-frontend-api.h>

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QList>
#include <QSpinBox>
#include <QString>
#include <QVBoxLayout>
#include <QWidget>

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
