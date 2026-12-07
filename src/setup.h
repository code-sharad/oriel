#pragma once

#include <QString>

// Whether an autostart file already launches Relay in the background. Only an
// uncommented line counts: a commented one asks for nothing.
bool hasRelayAutostart(const QString &contents);

// Registers Relay with the desktop: the whatsapp:// handler through xdg-mime,
// and Omarchy's autostart. Existing files are only appended to. Prints what it
// did and returns a process exit code.
int runRelaySetup();
