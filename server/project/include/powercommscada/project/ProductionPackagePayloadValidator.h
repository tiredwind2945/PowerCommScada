#pragma once
#include <QByteArrayView>
#include <QStringView>

namespace powercommscada::project {
/// Domain decoding only; never persists, restores, activates or publishes.
bool validateProductionPackagePayload(QStringView participantId, QByteArrayView payload);
} // namespace powercommscada::project
