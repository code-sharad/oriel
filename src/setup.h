#pragma once

#include <QString>

// Whether an autostart file already launches Oriel in the background. Only an
// uncommented line counts: a commented one asks for nothing.
bool hasOrielAutostart(const QString &contents);

// The autostart file with Oriel's line. Relay's old line is replaced in place
// when it is there, so an upgrader does not end up launching a missing binary.
QString mergeOrielAutostart(const QString &contents);

// Registers Oriel with the desktop: the whatsapp:// handler through xdg-mime,
// and Omarchy's autostart. Existing files are only appended to. Prints what it
// did and returns a process exit code.
int runOrielSetup();
