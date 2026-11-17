#pragma once
class QCoreApplication;
namespace powercommscada::app {
// Invoked only for the explicit local-forward profile; the managed profile is unchanged.
int runLocalForwardMain(QCoreApplication &application);
}
